#include "MAVLinkLib.h"

#include "EngineParts.h"

#include "EngineHost.h"
#include "EnginePlans.h"
#include "MissionCommandTree.h"
#include "MultiVehicleManager.h"
#include "QGCLoggingCategory.h"
#include "QmlObjectListModel.h"
#include "Vehicle.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QMetaObject>
#include <QtCore/QPointer>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <utility>

QGC_LOGGING_CATEGORY(EnginePlansLog, "DroneHub.EnginePlans")

namespace {

using Part = dh::MissionPart;
using Reason = dh::Missions::Cause::Reason;
using Key = std::pair<int, Part>;           ///< the vehicle, and the part of its plan

/// So long without progress, and the pilot reads that it is still being tried. The engine gives up after some 35 s
constexpr auto kSilent = std::chrono::seconds(10);

/// One part as the app has it: with the home position in front where the vehicle has it as item 0
struct List
{
    dh::MissionItems items;
    bool home = false;
};

/// On the thread of the engine
List listOf(const EngineParts &parts, uint8_t systemId, Part part)
{
    List list{parts.missions.plan(systemId)[part]};
    const auto vehicle = parts.engine.vehicle(systemId);
    const auto home = parts.missions.home(systemId);
    if (vehicle && dh::homeIsItem0(vehicle->autopilot, part) && home) {
        list.items.insert(list.items.begin(), *home);
        list.home = true;
    }
    return list;
}

bool sameItem(const dh::MissionItem &a, const dh::MissionItem &b)
{
    const auto same = [](float one, float other) { return std::bit_cast<uint32_t>(one) == std::bit_cast<uint32_t>(other); };       // NaN is a value here
    return a.command == b.command && a.frame == b.frame && a.autocontinue == b.autocontinue && a.x == b.x && a.y == b.y && same(a.z, b.z)
        && std::equal(a.params.begin(), a.params.end(), b.params.begin(), same);
}

/// Without the home position: the vehicle moves it by itself
bool samePlan(const List &a, const List &b)
{
    return std::equal(a.items.begin() + a.home, a.items.end(), b.items.begin() + b.home, b.items.end(), sameItem);
}

/// As PlanManager::_handleMissionItem makes them
PlanTransfer::Items itemsForApp(const List &list)
{
    PlanTransfer::Items items;
    items.reserve(list.items.size());
    for (const dh::MissionItem &item : list.items) {
        const MAV_FRAME frame = item.frame == MAV_FRAME_GLOBAL_INT ? MAV_FRAME_GLOBAL
                              : item.frame == MAV_FRAME_GLOBAL_RELATIVE_ALT_INT ? MAV_FRAME_GLOBAL_RELATIVE_ALT : MAV_FRAME(item.frame);
        const double scale = item.frame == MAV_FRAME_MISSION ? 1 : 1e-7;
        items.push_back(std::make_unique<MissionItem>(int(items.size()), MAV_CMD(item.command), frame,
                                                      item.params[0], item.params[1], item.params[2], item.params[3],
                                                      item.x * scale, item.y * scale, item.z,
                                                      item.autocontinue != 0, false /* isCurrentItem */));
    }
    return items;
}

/// As PlanManager::_handleMissionRequest sends them. No position: 0, as there
dh::MissionItem itemForEngine(const MissionItem &item)
{
    const auto position = [&item](double value) {
        const double scaled = item.frame() == MAV_FRAME_MISSION ? value : value * 1e7;
        return std::isfinite(scaled) && std::abs(scaled) <= std::numeric_limits<int32_t>::max() ? int32_t(std::llround(scaled)) : 0;
    };
    dh::MissionItem one;
    one.command = uint16_t(item.command());
    one.frame = uint8_t(item.frame());
    one.autocontinue = item.autoContinue();
    one.params = {float(item.param1()), float(item.param2()), float(item.param3()), float(item.param4())};
    one.x = position(item.param5());
    one.y = position(item.param6());
    one.z = float(item.param7());
    return one;
}

QString textOf(const dh::Missions::Cause &cause, const std::string &why)
{
    const QString text = EnginePlans::causeText(int(cause.reason), cause.item.value_or(-1), cause.result ? int(*cause.result) : -1);
    return text.isEmpty() ? QString::fromStdString(why) : text;
}

/// Why, and what the vehicle has now. `command`: the name of the one that the reason is about
QString textOf(const dh::Missions::Uploaded &part, const QString &command)
{
    using Has = dh::Missions::Uploaded::Has;
    dh::Missions::Cause cause = part.cause;
    if (!command.isEmpty()) {
        cause.item.reset();
    }
    QString why = textOf(cause, part.why);
    if (!command.isEmpty()) {
        why = EnginePlans::tr("%1. Item #%2 Command: %3").arg(why).arg(*part.cause.item).arg(command);     // as PlanManager says it
    }
    if (part.how == dh::Missions::Uploaded::How::NotSent) {
        return EnginePlans::tr("%1. Nothing was sent to the vehicle").arg(why);
    }
    switch (part.has) {
    case Has::Old:
        return EnginePlans::tr("%1. The vehicle still has the plan from before").arg(why);
    case Has::Empty:
        return EnginePlans::tr("%1. This part of the plan is empty in the vehicle now").arg(why);
    default:
        return EnginePlans::tr("%1. It is not known what the vehicle has now. Upload the plan again before the flight").arg(why);
    }
}

/// The words of the other plan warning, which stands beside this one
QString nameOf(Part part)
{
    return QCoreApplication::translate("PlanMasterController", part == Part::Mission ? "mission" : part == Part::Fence ? "geofence" : "rally points");
}

struct PartNow
{
    bool loading = false;
    double progress = 0;
    std::optional<List> list;               ///< only when it is Complete
};
struct VehicleNow
{
    std::map<Part, PartNow> parts;
    std::vector<Part> untrusted;            ///< neither the old one nor the new one may be there
};

}  // namespace

/// The way from the thread of the engine to the main one. It outlives EnginePlans when the engine does
struct EnginePlans::Mailbox
{
    std::mutex mutex;
    EnginePlans *owner = nullptr;

    void post(std::function<void(EnginePlans &)> work)
    {
        const std::lock_guard lock(mutex);
        if (owner) {
            (void) QMetaObject::invokeMethod(owner, [to = owner, work = std::move(work)]() { work(*to); }, Qt::QueuedConnection);
        }
    }
};

struct EnginePlans::Private
{
    struct Request
    {
        Key key;
        QPointer<QObject> receiver;
        Reply reply;
        double progress = 0;
        QElapsedTimer silent;               ///< since it began or went on
    };
    struct Watch
    {
        QPointer<QObject> receiver;
        std::function<bool(Items)> changed;
        bool asked = false;                 ///< it has loaded once: before that it waits for its first list
        std::optional<List> given;          ///< what the receiver has
        std::optional<List> latest;         ///< what the vehicle has
    };

    /// On the thread of the engine: uploads or erases that part, and calls the last one when it has ended
    using Begin = std::function<void(EngineParts &, uint8_t systemId, Part, dh::Missions::UploadDone)>;
    struct Sending
    {
        Key key;
        bool clears = false;
        bool nothingStays = false;          ///< of this part, when it is done
        dh::MissionItems items;             ///< as the app has them, with the home position in front if `home`
        bool home = false;
        Begin begin;
    };

    void send(EnginePlans &plans, Sending sending, QObject *receiver, Reply reply);
    void sent(EnginePlans &plans, int number, const Sending &sending, const dh::Missions::Uploaded &part, const std::optional<List> &list);

    QPointer<EngineHost> host;
    std::shared_ptr<Mailbox> mailbox = std::make_shared<Mailbox>();
    std::map<int, Request> requests;
    /// Apart from the requests: a count is no errand of the user, it waits for nobody's turn and nobody is told that the vehicle is silent
    std::map<int, std::pair<QPointer<QObject>, std::function<void(const Counted &)>>> counts;
    std::map<Key, Watch> watches;
    std::set<Key> unread;                   ///< The last reading has failed: the app has an empty list, and the vehicle perhaps a plan
    std::map<int, std::vector<Part>> untrusted;
    std::set<int> silent;                   ///< vehicles that do not answer, while something is still tried
    QTimer second;                          ///< only while there is a request
    int lastNumber = 0;

    /// The one that the engine is busy with: it does them in this order
    auto first(int vehicleId)
    {
        return std::find_if(requests.begin(), requests.end(), [vehicleId](const auto &entry) { return entry.second.key.first == vehicleId; });
    }

    void note(int vehicleId) const
    {
        Vehicle *const vehicle = MultiVehicleManager::instance()->getVehicleById(vehicleId);
        if (!vehicle) {
            return;
        }
        QStringList lines;
        if (silent.contains(vehicleId)) {
            lines << EnginePlans::tr("The vehicle does not answer about its plan. The app keeps trying");
        }
        if (const auto parts = untrusted.find(vehicleId); parts != untrusted.end() && !parts->second.empty()) {
            QStringList names;
            for (const Part part : parts->second) {
                names << nameOf(part);
            }
            lines << EnginePlans::tr("An upload was broken off, and the plan in the vehicle may be incomplete: %1. Upload it again before the flight")
                         .arg(names.join(QStringLiteral(", ")));
        }
        vehicle->setPlanNote(lines.join(QLatin1Char('\n')));
    }

    void silence()
    {
        std::set<int> now;
        for (const auto &[number, request] : requests) {
            const auto one = first(request.key.first);
            if (one->first == number && one->second.silent.durationElapsed() >= kSilent) {
                now.insert(request.key.first);
            }
        }
        std::set<int> all = std::exchange(silent, now);
        all.insert(now.begin(), now.end());
        for (const int vehicleId : all) {
            note(vehicleId);
        }
        if (requests.empty()) {
            second.stop();
        }
    }

    bool busy(const Key &key) const
    {
        return std::any_of(requests.begin(), requests.end(), [&key](const auto &entry) { return entry.second.key == key; });
    }

    void now(uint8_t systemId, VehicleNow vehicle)
    {
        untrusted[systemId] = vehicle.untrusted;
        note(systemId);
        for (auto &[part, state] : vehicle.parts) {
            const Key key(systemId, part);
            if (state.list) {
                (void) unread.erase(key);
            }
            if (const auto watch = watches.find(key); watch != watches.end() && state.list) {
                watch->second.latest = std::move(state.list);
            }
            // Of the oldest one: the engine does them in this order. By number, since who hears of it may ask for something else
            const auto request = std::find_if(requests.begin(), requests.end(), [&key](const auto &entry) { return entry.second.key == key; });
            if (request != requests.end() && state.loading && state.progress > request->second.progress) {
                request->second.progress = state.progress;
                request->second.silent.start();
                if (request->second.receiver) {
                    const Reply reply = request->second.reply;
                    reply.progress(state.progress);
                }
            }
        }
    }
};

EnginePlans::EnginePlans(EngineHost *host, QObject *parent)
    : QObject(parent)
    , _d(std::make_unique<Private>())
{
    _d->host = host;
    _d->mailbox->owner = this;
    // A PlanManager looks for its PlanTransfer once, when its vehicle is created: one from before would still send by itself
    MultiVehicleManager *const vehicles = MultiVehicleManager::instance();
    Q_ASSERT_X(vehicles->vehicles()->count() == 0, "EnginePlans", "there is a vehicle already");
    (void) connect(vehicles, &MultiVehicleManager::vehicleAdded, this, [this](const Vehicle *vehicle) { _d->note(vehicle->id()); });
    _d->second.setInterval(std::chrono::seconds(1));
    (void) connect(&_d->second, &QTimer::timeout, this, [this]() { _d->silence(); });
    (void) connect(host, &EngineHost::stateChanged, this, &EnginePlans::_hostChanged);
    (void) host->post([mailbox = _d->mailbox](EngineParts &parts) {
        parts.missions.onChange([mailbox, &parts](uint8_t systemId) {
            VehicleNow now;
            for (const Part part : dh::kMissionParts) {
                const dh::Missions::Status status = parts.missions.status(systemId, part);
                PartNow &one = now.parts[part];
                one.loading = status.state == dh::Missions::State::Loading;
                one.progress = status.progress;
                if (status.state == dh::Missions::State::Complete) {
                    one.list = listOf(parts, systemId, part);
                }
            }
            for (const dh::Missions::Warning &warning : parts.missions.warnings(systemId)) {
                if (warning.kind == dh::Missions::Warning::Kind::Untrusted && warning.part) {
                    now.untrusted.push_back(*warning.part);
                }
            }
            mailbox->post([systemId, now](EnginePlans &plans) {
                plans._d->now(systemId, now);
                plans._offerChanges();
            });
        });
    });
    PlanTransfer::setInstance(this);
}

EnginePlans::~EnginePlans()
{
    if (PlanTransfer::instance() == this) {
        PlanTransfer::setInstance(nullptr);
    }
    const std::lock_guard lock(_d->mailbox->mutex);
    _d->mailbox->owner = nullptr;
}

void EnginePlans::load(int vehicleId, MAV_MISSION_TYPE part, QObject *receiver, Reply reply)
{
    const int number = _request(vehicleId, part, receiver, std::move(reply));
    const bool posted = _d->host && _d->host->post([mailbox = _d->mailbox, number, systemId = uint8_t(vehicleId), part = Part(part)](EngineParts &parts) {
        parts.missions.load(systemId, {part}, [mailbox, number, systemId, &parts](const std::vector<dh::Missions::Loaded> &all) {
            const dh::Missions::Loaded &loaded = all.front();
            if (loaded.status.state == dh::Missions::State::Complete) {
                mailbox->post([number, list = listOf(parts, systemId, loaded.part)](EnginePlans &plans) {
                    if (const auto request = plans._d->requests.find(number); request != plans._d->requests.end()) {
                        if (const auto watch = plans._d->watches.find(request->second.key); watch != plans._d->watches.end()) {
                            watch->second.asked = true;
                            watch->second.given = watch->second.latest = list;
                        }
                        (void) plans._d->unread.erase(request->second.key);
                    }
                    plans._end(number, QString(), itemsForApp(list));
                });
            } else {
                mailbox->post([number, status = loaded.status](EnginePlans &plans) {
                    qCWarning(EnginePlansLog) << "not read:" << status.why.c_str();
                    if (const auto request = plans._d->requests.find(number); request != plans._d->requests.end()) {
                        if (const auto watch = plans._d->watches.find(request->second.key); watch != plans._d->watches.end()) {
                            watch->second.asked = true;     // from now on the app has nothing: it hears of the next complete reading
                            watch->second.given.reset();
                            watch->second.latest.reset();
                        }
                        (void) plans._d->unread.insert(request->second.key);
                    }
                    plans._end(number, textOf(status.cause, status.why), {});
                });
            }
        });
    });
    if (!posted) {
        _endLater(number, tr("The engine of DroneHub is not running. Start the app again"));
    }
}

void EnginePlans::readBeforeArm(int vehicleId)
{
    if (_d->host) {
        (void) _d->host->post([systemId = uint8_t(vehicleId)](EngineParts &parts) { parts.missions.readBeforeArm(systemId); });
    }
}

void EnginePlans::write(int vehicleId, MAV_MISSION_TYPE part, const QList<MissionItem *> &items, QObject *receiver, Reply reply)
{
    const Vehicle *const vehicle = MultiVehicleManager::instance()->getVehicleById(vehicleId);
    Private::Sending sending;
    sending.key = Key(vehicleId, Part(part));
    sending.home = vehicle && vehicle->apmFirmware() && part == MAV_MISSION_TYPE_MISSION;
    sending.nothingStays = items.count() <= int(sending.home);
    for (const MissionItem *const item : items) {
        sending.items.push_back(itemForEngine(*item));
    }
    sending.begin = [all = sending.items, home = sending.home](EngineParts &parts, uint8_t systemId, Part one, dh::Missions::UploadDone done) {
        dh::MissionPlan plan;
        plan[one].assign(all.begin() + (home && !all.empty()), all.end());
        if (one == Part::Mission && !home) {
            for (dh::MissionItem &item : plan[one]) {
                if (item.command == MAV_CMD_DO_JUMP) {
                    item.params[0] += 1;            // PlanManager counts as the vehicle, and the engine as the user
                }
            }
        }
        // Only this part: the others stay in the vehicle as they are
        parts.missions.upload(systemId, std::move(plan), home && !all.empty() ? all.front() : dh::MissionItem(), {one}, std::move(done));
    };
    _d->send(*this, std::move(sending), receiver, std::move(reply));
}

void EnginePlans::clear(int vehicleId, MAV_MISSION_TYPE part, QObject *receiver, Reply reply)
{
    Private::Sending sending;
    sending.key = Key(vehicleId, Part(part));
    sending.clears = true;
    sending.nothingStays = true;
    sending.begin = [](EngineParts &parts, uint8_t systemId, Part one, dh::Missions::UploadDone done) {
        parts.missions.clear(systemId, {one}, std::move(done));
    };
    _d->send(*this, std::move(sending), receiver, std::move(reply));
}

void EnginePlans::Private::send(EnginePlans &plans, Sending sending, QObject *receiver, Reply reply)
{
    const Key key = sending.key;
    const int number = plans._request(key.first, MAV_MISSION_TYPE(key.second), receiver, std::move(reply));
    if (sending.nothingStays && unread.contains(key)) {
        // The app shows nothing only because it could not read it: the user would erase what they have never seen
        plans._endLater(number, tr("The plan in the vehicle could not be read, so it is not erased. Load it from the vehicle first. Nothing was sent to the vehicle"));
        return;
    }
    const bool posted = host && host->post([box = mailbox, number, sending = std::move(sending)](EngineParts &parts) {
        const auto systemId = uint8_t(sending.key.first);
        sending.begin(parts, systemId, sending.key.second, [box, number, sending, systemId, &parts](const std::vector<dh::Missions::Uploaded> &all) {
            std::optional<List> list;
            if (parts.missions.status(systemId, sending.key.second).state == dh::Missions::State::Complete) {
                list = listOf(parts, systemId, sending.key.second);
            }
            box->post([number, sending, one = all.front(), list](EnginePlans &to) { to._d->sent(to, number, sending, one, list); });
        });
    });
    if (!posted) {
        plans._endLater(number, tr("The engine of DroneHub is not running. Start the app again"));
    }
}

/// `list`: what the vehicle has now, when the engine knows it
void EnginePlans::Private::sent(EnginePlans &plans, int number, const Sending &sending, const dh::Missions::Uploaded &part, const std::optional<List> &list)
{
    if (!requests.contains(number)) {
        return;
    }
    if (part.uploaded()) {
        (void) unread.erase(sending.key);
    }
    if (const auto watch = watches.find(sending.key); watch != watches.end()) {
        watch->second.asked = true;
        watch->second.latest = list;
        if (part.uploaded()) {
            watch->second.given = list;
        } else if (sending.clears || sending.key.second != Part::Mission) {
            watch->second.given.reset();    // The managers have thrown theirs away: they get again what is there. That of the mission has not
        }
    }
    if (part.uploaded()) {
        plans._end(number, QString(), list ? itemsForApp(*list) : Items());
        return;
    }
    qCWarning(EnginePlansLog) << "not uploaded:" << part.why.c_str();
    QString command;
    const int index = part.cause.item.value_or(0) - (sending.home ? 0 : 1);
    // Only of the mission: the corner of a geofence has no name that a pilot knows
    if (sending.key.second == Part::Mission && part.cause.item.value_or(0) > 0 && index < int(sending.items.size())) {
        command = MissionCommandTree::instance()->friendlyName(MAV_CMD(sending.items[size_t(index)].command));
    }
    plans._end(number, textOf(part, command), {});
}

void EnginePlans::count(int vehicleId, MAV_MISSION_TYPE part, QObject *receiver, std::function<void(const Counted &)> counted)
{
    const int number = ++_d->lastNumber;
    _d->counts[number] = {receiver, std::move(counted)};
    const bool posted = _d->host && _d->host->post([mailbox = _d->mailbox, number, systemId = uint8_t(vehicleId), part = Part(part)](EngineParts &parts) {
        parts.missions.count(systemId, part, [mailbox, number](const dh::Missions::Counted &result) {
            mailbox->post([number, told = Counted{result.count, result.gaveWay}](EnginePlans &plans) { plans._counted(number, told); });
        });
    });
    if (!posted) {
        (void) QMetaObject::invokeMethod(this, [this, number]() { _counted(number, Counted()); }, Qt::QueuedConnection);     // no engine: a failure
    }
}

/// Whatever comes first: the answer of the engine, or that it has stopped
void EnginePlans::_counted(int number, const Counted &told)
{
    const auto found = _d->counts.find(number);
    if (found == _d->counts.end()) {
        return;
    }
    const auto [receiver, counted] = std::move(found->second);
    _d->counts.erase(found);
    if (receiver) {
        counted(told);
    }
}

void EnginePlans::watch(int vehicleId, MAV_MISSION_TYPE part, QObject *receiver, std::function<bool(Items)> changed)
{
    std::erase_if(_d->watches, [](const auto &entry) { return !entry.second.receiver; });
    Private::Watch watch;
    watch.receiver = receiver;
    watch.changed = std::move(changed);
    _d->watches[Key(vehicleId, Part(part))] = std::move(watch);
}

int EnginePlans::_request(int vehicleId, MAV_MISSION_TYPE part, QObject *receiver, Reply reply)
{
    const int number = ++_d->lastNumber;
    Private::Request &request = _d->requests[number];
    request.key = Key(vehicleId, Part(part));
    request.receiver = receiver;
    request.reply = std::move(reply);
    request.silent.start();
    _d->second.start();
    return number;
}

/// Whatever comes first: the answer of the engine, or that it has stopped
void EnginePlans::_end(int number, const QString &error, Items items)
{
    const auto found = _d->requests.find(number);
    if (found == _d->requests.end()) {
        return;
    }
    const Private::Request request = std::move(found->second);
    _d->requests.erase(found);
    if (const auto next = _d->first(request.key.first); next != _d->requests.end()) {
        next->second.silent.start();                    // it has only waited until now
    }
    _d->silence();
    if (request.receiver) {
        request.reply.ended(error, std::move(items));
    }
    _offerChanges();
}

void EnginePlans::_endLater(int number, const QString &error)
{
    (void) QMetaObject::invokeMethod(this, [this, number, error]() { _end(number, error, {}); }, Qt::QueuedConnection);
}

void EnginePlans::_hostChanged()
{
    if (!_d->host || _d->host->state() == EngineHost::State::Running) {
        return;
    }
    const QString why = _d->host->error();
    const QString text = why.isEmpty() ? tr("The engine of DroneHub is not running. Start the app again")
                                       : tr("The engine of DroneHub has failed: %1. Start the app again").arg(why);
    std::vector<int> numbers;
    for (const auto &[number, request] : _d->requests) {
        numbers.push_back(number);
    }
    for (const int number : numbers) {
        _end(number, text, {});
    }
    numbers.clear();
    for (const auto &[number, one] : _d->counts) {
        numbers.push_back(number);
    }
    for (const int number : numbers) {
        _counted(number, Counted());
    }
}

void EnginePlans::_offerChanges()
{
    std::vector<Key> keys;
    for (const auto &[key, watch] : _d->watches) {
        keys.push_back(key);
    }
    for (const Key &key : keys) {
        const auto found = _d->watches.find(key);       // who is told may do anything
        if (found == _d->watches.end()) {
            continue;
        }
        Private::Watch &watch = found->second;
        if (!watch.receiver || !watch.asked || !watch.latest || _d->busy(key) || (watch.given && samePlan(*watch.given, *watch.latest))) {
            continue;
        }
        const std::optional<List> before = std::exchange(watch.given, watch.latest);
        const auto changed = watch.changed;
        if (!changed(itemsForApp(*watch.latest))) {
            if (const auto again = _d->watches.find(key); again != _d->watches.end()) {
                again->second.given = before;
            }
        }
    }
}

QString EnginePlans::partName(int part)
{
    return nameOf(Part(part));
}

QString EnginePlans::causeText(int reason, int item, int result)
{
    QString text;
    switch (Reason(reason)) {
    case Reason::None:
        break;
    case Reason::NeverHeard:
        text = tr("The engine has not heard this vehicle");
        break;
    case Reason::Lost:
        text = tr("The connection to the vehicle is lost");
        break;
    case Reason::TwoAddresses:
        text = tr("The vehicle is heard at two addresses. There may be two vehicles with the same number");
        break;
    case Reason::AnotherVehicle:
        text = tr("Another vehicle with the same number has come");
        break;
    case Reason::NotIdentified:
        text = tr("After the connection was lost it is not certain that this is the same vehicle");
        break;
    case Reason::NoAnswer:
        text = tr("The vehicle does not answer");
        break;
    case Reason::LinkRefuses:
        text = tr("Nothing could be sent over the link");
        break;
    case Reason::StoppedAsking:
        text = tr("The vehicle has stopped asking for the plan");
        break;
    case Reason::AsksAgain:
        text = tr("The vehicle asks for the same item again and again");
        break;
    case Reason::BeginsAgain:
        text = tr("The transfer was broken off too often");
        break;
    case Reason::Refused:
        text = tr("The vehicle has refused it");
        break;
    case Reason::Cancelled:
        text = tr("The vehicle has cancelled the transfer");
        break;
    case Reason::BreaksOff:
        text = tr("The vehicle breaks the transfer off at the same item");
        break;
    case Reason::OnlyRounded:
        text = tr("The vehicle sends the position only rounded");
        break;
    case Reason::Armed:
        text = tr("The vehicle is armed. A plan can be changed only when it is disarmed");
        break;
    case Reason::MayBeArmed:
        text = tr("It is not known whether the vehicle is armed");
        break;
    case Reason::WrongPlan:
        text = tr("There is a mistake in the plan");
        break;
    case Reason::NotWrittenDown:
        text = tr("The state of the upload could not be saved on this computer");
        break;
    case Reason::AnotherUpload:
        text = tr("Another upload is going on");
        break;
    case Reason::AnotherPlan:
        text = tr("The vehicle has another plan than the one that was sent");
        break;
    case Reason::Untrusted:
        text = tr("It is not known whether the whole plan is in the vehicle");
        break;
    case Reason::Gone:
        text = tr("The uploaded plan is not in the vehicle any more");
        break;
    case Reason::Unverified:
        text = tr("The plan in the vehicle was not uploaded from here, or somebody has changed it");
        break;
    }
    if (text.isEmpty()) {
        return text;
    }
    switch (result) {
    case MAV_MISSION_UNSUPPORTED_FRAME:
        text = tr("%1: it does not support this altitude or coordinate frame").arg(text);
        break;
    case MAV_MISSION_UNSUPPORTED:
        text = tr("%1: it does not support this command").arg(text);
        break;
    case MAV_MISSION_NO_SPACE:
        text = tr("%1: there is no room for so many items").arg(text);
        break;
    case MAV_MISSION_INVALID:
    case MAV_MISSION_INVALID_PARAM1:
    case MAV_MISSION_INVALID_PARAM2:
    case MAV_MISSION_INVALID_PARAM3:
    case MAV_MISSION_INVALID_PARAM4:
    case MAV_MISSION_INVALID_PARAM5_X:
    case MAV_MISSION_INVALID_PARAM6_Y:
    case MAV_MISSION_INVALID_PARAM7:
        text = tr("%1: a value is not valid").arg(text);
        break;
    case MAV_MISSION_DENIED:
        text = tr("%1: it takes no plan from this station now").arg(text);
        break;
    default:
        if (result >= 0) {
            text = tr("%1 (code %2)").arg(text).arg(result);
        }
    }
    if (item == 0) {
        text = tr("%1. Home position").arg(text);
    } else if (item > 0) {
        text = tr("%1. Item %2").arg(text).arg(item);
    }
    return text;
}
