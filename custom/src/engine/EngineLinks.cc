#include "MAVLinkLib.h"          // before the engine, as in all files that need both (engine.cmake)

#include "EngineParts.h"
#include "EngineTransport.h"

#include "AppMessages.h"
#include "EngineHost.h"
#include "EngineLink.h"
#include "EngineLinks.h"
#include "EngineState.h"
#include "Fact.h"
#include "MavlinkSettings.h"
#include "QGCLoggingCategory.h"
#include "SettingsManager.h"

#include <QtCore/QMetaObject>

#include <algorithm>

QGC_LOGGING_CATEGORY(EngineLinksLog, "DroneHub.EngineLinks")

EngineLinks::EngineLinks(EngineHost &host, QObject *parent)
    : QObject(parent)
    , _host(host)
    , _switchedOn(EngineHost::switchedOn())
{
    _state = new EngineState(host, *this);
    (void) connect(&_host, &EngineHost::stateChanged, this, &EngineLinks::_hostChanged);
}

EngineLinks::~EngineLinks() = default;

bool EngineLinks::_isOn() const
{
    return _switchedOn || _host.state() != EngineHost::State::Off;
}

bool EngineLinks::create(SharedLinkConfigurationPtr &config, SharedLinkInterfacePtr &link)
{
    if (!_isOn() || !EngineTransport::forVehicles(*config)) {
        return false;
    }
    if (const QString why = EngineTransport::refusal(*config); !why.isEmpty()) {
        config->setSuppressAutoReconnect(true);     // it would be the same the next time
        qCWarning(EngineLinksLog) << config->name() << "is not opened:" << why;
        if (!config->isAutoConnect() || !_refused.contains(config->name())) {
            _refused.insert(config->name());
            QGC::showAppMessage(tr("Link %1 was not opened. %2").arg(config->name(), why));
        }
        return true;
    }
    _watchSigning();
    link = std::make_shared<EngineLink>(config, *this);
    return true;
}

bool EngineLinks::carriesVehicles(const LinkInterface &link) const
{
    if (!_isOn() || link.isEngineLink()) {
        return true;
    }
    // What is left are logs and the mock, and forwarding to another computer: a vehicle that is heard back from there would
    // get commands past the engine
    const SharedLinkConfigurationPtr config = link.linkConfiguration();
    return config && !config->isForwarding() && !EngineTransport::forVehicles(*config);
}

quint64 EngineLinks::_add(EngineLink *link)
{
    (void) _links.insert(++_lastTicket, link);
    return _lastTicket;
}

EngineLink *EngineLinks::_byEngineId(int id) const
{
    const auto found = std::find_if(_links.begin(), _links.end(), [id](const EngineLink *link) { return link->_engineId == id; });
    return found == _links.end() ? nullptr : *found;
}

QList<EngineLink *> EngineLinks::_inOrder() const
{
    QList<EngineLink *> result = _links.values();
    std::sort(result.begin(), result.end(), [](const EngineLink *a, const EngineLink *b) { return a->_ticket < b->_ticket; });
    return result;
}

void EngineLinks::_tell(quint64 ticket, std::function<void(EngineLink &)> what)
{
    (void) QMetaObject::invokeMethod(this, [this, ticket, what = std::move(what)]() {
        if (EngineLink *const link = _links.value(ticket)) {
            what(*link);
        }
    }, Qt::QueuedConnection);
}

/// The engine reads signed messages without checking them, and signs none: such a vehicle ignores all that we send
void EngineLinks::_watchSigning()
{
    if (_watching) {
        return;
    }
    _watching = _host.post([this](EngineParts &parts) {
        (void) parts.engine.listen({.componentId = MAV_COMP_ID_AUTOPILOT1, .messageId = MAVLINK_MSG_ID_HEARTBEAT},
                                   [this](const mavlink_message_t &message, dh::Engine::LinkId) {
            if (!(message.incompat_flags & MAVLINK_IFLAG_SIGNED)) {
                return;
            }
            (void) QMetaObject::invokeMethod(this, [this, vehicle = int(message.sysid)]() {
                if (!_signed.contains(vehicle)) {
                    _signed.insert(vehicle);
                    qCWarning(EngineLinksLog) << "vehicle" << vehicle << "signs its messages";
                    QGC::showAppMessage(tr("Vehicle %1 signs its messages and asks for signed ones. The new engine cannot sign yet: "
                                           "the vehicle may ignore all commands.").arg(vehicle));
                }
            }, Qt::QueuedConnection);
        });
    });
}

void EngineLinks::_hostChanged()
{
    if (_host.state() == EngineHost::State::Running) {
        // Not in the constructor: the plugin is there before the settings are
        // The engine has got it at the start, and numbers its messages by it. Those of QGC change at once: for the vehicle these
        // would be two stations
        (void) connect(SettingsManager::instance()->mavlinkSettings()->gcsMavlinkSystemID(), &Fact::rawValueChanged, this, [this]() {
            if (_host.state() == EngineHost::State::Running) {
                QGC::showAppMessage(tr("The new engine uses the changed MAVLink System ID only after a restart of the app."));
            }
        });
        return;
    }
    // Nothing is open any more, and no answer comes for a link that waits for one
    const QList<EngineLink *> links = _links.values();
    for (EngineLink *const link : links) {
        if (link->_leaving) {
            (void) QMetaObject::invokeMethod(link, &EngineLink::_isGone, Qt::QueuedConnection);
        }
    }
    if (_host.state() == EngineHost::State::Failed) {
        QGC::showAppMessage(tr("The engine has stopped because of an error: %1. Nothing is sent to the vehicle any more. "
                               "Restart the app when the vehicle is safe.").arg(_host.error()));
    }
}
