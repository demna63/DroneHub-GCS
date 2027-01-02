#include "MAVLinkLib.h"          // before the engine, as in all files that need both (engine.cmake)

#include "EngineParts.h"

#include "AppMessages.h"
#include "AudioOutput.h"
#include "EngineHost.h"
#include "EngineLink.h"
#include "EngineLinks.h"
#include "EngineState.h"
#include "MultiVehicleManager.h"
#include "QmlObjectListModel.h"
#include "Vehicle.h"
#include "VehicleLinkManager.h"

#include <QtCore/QMetaObject>

#include <algorithm>
#include <chrono>

namespace {

/// Well within the time after which VehicleLinkManager calls a link lost of which it hears nothing
constexpr int kAskMsecs = 500;
/// As long as a vehicle without a heartbeat is not lost
constexpr std::chrono::milliseconds kAnswersFor{3500};

}  // namespace

/// On the thread of the engine
struct EngineState::OnEngine
{
    static QList<Told> all(const dh::Engine &engine)
    {
        QList<Told> result;
        const auto now = std::chrono::steady_clock::now();
        for (const dh::Engine::Vehicle &vehicle : engine.vehicles()) {
            Told told{.id = vehicle.systemId, .link = vehicle.link, .lost = vehicle.lost, .sameId = vehicle.sameId,
                      .twoAddresses = vehicle.twoAddresses, .deaf = vehicle.deaf, .ways = {}};
            for (const dh::Engine::Way &way : vehicle.ways) {
                // A link can have several: one for each address where the vehicle was heard lately
                auto one = std::find_if(told.ways.begin(), told.ways.end(), [&way](const Way &known) { return known.link == way.link; });
                if (one == told.ways.end()) {
                    one = told.ways.insert(told.ways.end(), Way{.link = way.link});
                }
                if (!way.silent && (!one->heard || way.current)) {
                    one->loss = way.lossPercent.value_or(-1);
                }
                one->heard = one->heard || !way.silent;
                one->answers = one->answers || (way.lastAnswer && now - *way.lastAnswer <= kAnswersFor);
            }
            result.append(told);
        }
        return result;
    }
};

EngineState::EngineState(EngineHost &host, EngineLinks &links)
    : QObject(&links)
    , _host(host)
    , _links(links)
{
    _timer.setInterval(kAskMsecs);
    (void) connect(&_timer, &QTimer::timeout, this, &EngineState::_ask);
    (void) connect(&_host, &EngineHost::stateChanged, this, &EngineState::_hostChanged);
    (void) connect(&_host, &EngineHost::answersChanged, this, &EngineState::_answersChanged);
    _hostChanged();
}

EngineState::~EngineState() = default;

void EngineState::_hostChanged()
{
    if (_host.state() == EngineHost::State::Running) {
        // What changes is told at once, and all of it again and again: what is not told any more counts as lost
        (void) _host.post([this](EngineParts &parts) {
            parts.engine.onEvent([this, &engine = parts.engine](const dh::Engine::Event &event) {
                const bool switched = event.kind == dh::Engine::Event::Kind::LinkChanged;
                (void) QMetaObject::invokeMethod(this, [this, all = OnEngine::all(engine), switched, vehicle = int(event.systemId),
                                                        link = event.link]() {
                    _told(all);
                    if (switched) {
                        _switched(vehicle, link);
                    }
                }, Qt::QueuedConnection);
            });
        });
        _timer.start();
        return;
    }
    _timer.stop();
    if (_host.state() == EngineHost::State::Failed) {
        // Every link is closed. Why, EngineLinks says
        QList<Told> all;
        for (auto vehicle = _vehicles.constBegin(); vehicle != _vehicles.constEnd(); ++vehicle) {
            all.append(Told{.id = vehicle.key().toInt(), .lost = true, .ways = {}});
        }
        _told(all);
    }
}

void EngineState::_ask()
{
    if (!_host.answers()) {
        return;
    }
    (void) _host.post([this](EngineParts &parts) {
        (void) QMetaObject::invokeMethod(this, [this, all = OnEngine::all(parts.engine)]() {
            _told(all);
        }, Qt::QueuedConnection);
    });
}

void EngineState::_answersChanged()
{
    if (_host.state() != EngineHost::State::Running) {
        return;                         // _hostChanged()
    }
    if (_host.answers()) {
        _ask();
    } else {
        _engineIsSilent();
    }
}

/// It runs, and does not answer: it hangs, or the computer is too slow for it. QGC calls the vehicle lost by itself then, because no
/// heartbeat comes through. The list of the links must not go on saying what was true when the engine last spoke
void EngineState::_engineIsSilent()
{
    QList<Told> all;
    for (auto vehicle = _vehicles.constBegin(); vehicle != _vehicles.constEnd(); ++vehicle) {
        all.append(Told{.id = vehicle.key().toInt(), .silent = true, .ways = {}});
    }
    _told(all);
}

void EngineState::_told(const QList<Told> &all)
{
    if (_host.state() == EngineHost::State::Stopped) {
        return;                         // at the exit of the app: what was on its way
    }
    QVariantMap vehicles;
    QStringList warnings;
    // What the engine itself has is no warning that ends with the vehicle: a message that was closed is forgotten in a minute
    const QString trouble = _trouble();
    if (!trouble.isEmpty()) {
        warnings.append(trouble);
    }
    if (_said.value(0) != trouble) {
        _said.insert(0, trouble);
        if (!trouble.isEmpty()) {
            AudioOutput::instance()->say(trouble);
        }
    }
    for (const Told &told : all) {
        Vehicle *const vehicle = MultiVehicleManager::instance()->getVehicleById(told.id);
        if (!vehicle) {
            continue;                   // not yet, or the user has closed it
        }
        VehicleLinkManager *const manager = vehicle->vehicleLinkManager();
        (void) connect(manager, &VehicleLinkManager::engineLinkWanted, this, &EngineState::_wanted, Qt::UniqueConnection);

        // Lost is for the engine to say: with two vehicles of one id the other one may still be heard
        QList<const LinkInterface *> heard;
        for (const Way &way : told.ways) {
            const EngineLink *const link = _links._byEngineId(way.link);
            if (link && way.heard && !told.lost) {
                heard.append(link);
            }
        }
        if (!told.silent) {
            manager->engineSays(heard, _links._byEngineId(told.link));
        }

        const QString warning = _warning(told);
        if (!warning.isEmpty()) {
            warnings.append(_named(told.id, warning));
        }
        if (_said.value(told.id) != warning) {
            // When it ends nothing is said: that only takes the warning away, and does not mean that the vehicle hears us
            _said.insert(told.id, warning);
            if (!warning.isEmpty()) {
                AudioOutput::instance()->say(_named(told.id, warning));
            }
        }
        vehicles.insert(QString::number(told.id), QVariantMap{
            {QStringLiteral("warning"), warning},
            {QStringLiteral("ways"), _ways(told, *vehicle)},
        });
    }
    if (vehicles != _vehicles || warnings != _warnings) {
        _vehicles = vehicles;
        _warnings = warnings;
        emit changed();
    }
}

QString EngineState::_trouble() const
{
    if (_host.state() == EngineHost::State::Failed) {
        return tr("The engine has stopped because of an error. Nothing is sent to the vehicle. Restart the app when the vehicle is safe.");
    }
    if (!_host.answers() && _vehicles.isEmpty()) {
        return tr("The part of the app that talks to the vehicle does not answer. Nothing is sent.");
    }
    return {};
}

QString EngineState::_warning(const Told &told) const
{
    if (told.silent) {
        return tr("The part of the app that talks to the vehicle does not answer. What the links are like is not known.");
    }
    if (told.sameId) {
        return tr("Two vehicles have the same number (%1). Commands are sent to neither. Disconnect one of them.").arg(told.id);
    }
    if (told.twoAddresses) {
        return tr("The vehicle is heard from two addresses. Commands are stopped until only one is left.");
    }
    if (told.deaf) {
        const bool other = std::any_of(told.ways.begin(), told.ways.end(), [&told](const Way &way) {
            return way.link != told.link && way.heard && way.answers;
        });
        return other ? tr("The vehicle does not hear us on this link, and on the other one there may be another vehicle.")
                     : tr("The vehicle is seen, but commands do not reach it.");
    }
    return {};
}

QVariantList EngineState::_ways(const Told &told, Vehicle &vehicle) const
{
    QVariantList result;
    // The engine forgets a way on which nothing comes. Here it stays, as lost, as long as its link is there
    for (const EngineLink *const link : _links._inOrder()) {
        if (!vehicle.vehicleLinkManager()->containsLink(const_cast<EngineLink *>(link))) {
            continue;
        }
        const auto found = std::find_if(told.ways.begin(), told.ways.end(), [link](const Way &way) { return way.link == link->_engineId; });
        const Way way = found == told.ways.end() ? Way() : *found;
        const bool main = link->_engineId == told.link;
        QString text;
        if (told.silent) {
            text = tr("Not known: the app does not answer");
        } else if (!way.heard) {
            text = link->_reason.isEmpty() ? tr("The connection is lost") : tr("The connection is lost: %1").arg(link->_reason);
        } else if (main && told.deaf) {
            text = tr("The vehicle does not hear us");
        } else {
            text = way.answers ? tr("The vehicle answers us") : tr("The vehicle is seen");
        }
        result.append(QVariantMap{
            {QStringLiteral("name"), link->linkConfiguration()->name()},
            {QStringLiteral("main"), main},
            {QStringLiteral("heard"), way.heard},
            {QStringLiteral("loss"), way.heard && way.loss >= 0 ? qRound(way.loss) : -1},
            {QStringLiteral("text"), text},
        });
    }
    return result;
}

void EngineState::_switched(int vehicleId, int link)
{
    const EngineLink *const now = _links._byEngineId(link);
    if (!now || !MultiVehicleManager::instance()->getVehicleById(vehicleId)) {
        return;
    }
    const QString text = _named(vehicleId, tr("Communication switched: %1").arg(now->linkConfiguration()->name()));
    AudioOutput::instance()->say(text);
    QGC::showAppMessage(text);
}

void EngineState::_wanted(int vehicleId, LinkInterface *link)
{
    const auto *const wanted = qobject_cast<EngineLink *>(link);
    if (!wanted) {
        return;
    }
    const QString no = _named(vehicleId, tr("The link was not changed to %1: the vehicle is not heard there, or two vehicles have the same number.")
                                             .arg(wanted->linkConfiguration()->name()));
    const bool posted = _host.post([this, vehicleId, id = wanted->_engineId, no](EngineParts &parts) {
        if (!parts.engine.useLink(static_cast<uint8_t>(vehicleId), id)) {
            (void) QMetaObject::invokeMethod(this, [no]() { QGC::showAppMessage(no); }, Qt::QueuedConnection);
        }
    });
    if (!posted) {
        QGC::showAppMessage(_named(vehicleId, tr("The link was not changed: the engine is not running.")));
    }
}

QString EngineState::_named(int vehicleId, const QString &text) const
{
    return MultiVehicleManager::instance()->vehicles()->count() > 1 ? tr("Vehicle %1: %2").arg(vehicleId).arg(text) : text;
}
