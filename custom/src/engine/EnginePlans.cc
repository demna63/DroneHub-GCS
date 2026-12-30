#include "MAVLinkLib.h"

#include "EngineParts.h"

#include "EngineHost.h"
#include "EnginePlans.h"
#include "QGCLoggingCategory.h"

#include <QtCore/QMetaObject>
#include <QtCore/QPointer>

#include <algorithm>
#include <bit>
#include <map>
#include <mutex>
#include <optional>
#include <utility>

QGC_LOGGING_CATEGORY(EnginePlansLog, "DroneHub.EnginePlans")

namespace {

using Part = dh::MissionPart;
using Reason = dh::Missions::Cause::Reason;
using Key = std::pair<int, Part>;           ///< the vehicle, and the part of its plan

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

QString textOf(const dh::Missions::Status &status)
{
    const dh::Missions::Cause &cause = status.cause;
    const QString text = EnginePlans::causeText(int(cause.reason), cause.item.value_or(-1), cause.result ? int(*cause.result) : -1);
    return text.isEmpty() ? QString::fromStdString(status.why) : text;
}

struct PartNow
{
    bool loading = false;
    double progress = 0;
    std::optional<List> list;               ///< only when it is Complete
};
using VehicleNow = std::map<Part, PartNow>;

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
    };
    struct Watch
    {
        QPointer<QObject> receiver;
        std::function<bool(Items)> changed;
        bool asked = false;                 ///< it has loaded once: before that it waits for its first list
        std::optional<List> given;          ///< what the receiver has
        std::optional<List> latest;         ///< what the vehicle has
    };

    QPointer<EngineHost> host;
    std::shared_ptr<Mailbox> mailbox = std::make_shared<Mailbox>();
    std::map<int, Request> requests;
    std::map<Key, Watch> watches;
    int lastNumber = 0;

    bool busy(const Key &key) const
    {
        return std::any_of(requests.begin(), requests.end(), [&key](const auto &entry) { return entry.second.key == key; });
    }

    void now(uint8_t systemId, VehicleNow vehicle)
    {
        for (auto &[part, state] : vehicle) {
            const Key key(systemId, part);
            if (const auto watch = watches.find(key); watch != watches.end() && state.list) {
                watch->second.latest = std::move(state.list);
            }
            // Of the oldest one: the engine does them in this order. By number, since who hears of it may ask for something else
            const auto request = std::find_if(requests.begin(), requests.end(), [&key](const auto &entry) { return entry.second.key == key; });
            if (request != requests.end() && state.loading && state.progress > request->second.progress) {
                request->second.progress = state.progress;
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
    (void) connect(host, &EngineHost::stateChanged, this, &EnginePlans::_hostChanged);
    (void) host->post([mailbox = _d->mailbox](EngineParts &parts) {
        parts.missions.onChange([mailbox, &parts](uint8_t systemId) {
            VehicleNow now;
            for (const Part part : dh::kMissionParts) {
                const dh::Missions::Status status = parts.missions.status(systemId, part);
                PartNow &one = now[part];
                one.loading = status.state == dh::Missions::State::Loading;
                one.progress = status.progress;
                if (status.state == dh::Missions::State::Complete) {
                    one.list = listOf(parts, systemId, part);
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
                    }
                    plans._end(number, textOf(status), {});
                });
            }
        });
    });
    if (!posted) {
        _endLater(number, tr("The engine of DroneHub is not running. Start the app again"));
    }
}

void EnginePlans::write(int vehicleId, MAV_MISSION_TYPE part, const QList<MissionItem *> &, QObject *receiver, Reply reply)
{
    _refuse(vehicleId, part, receiver, std::move(reply));
}

void EnginePlans::clear(int vehicleId, MAV_MISSION_TYPE part, QObject *receiver, Reply reply)
{
    _refuse(vehicleId, part, receiver, std::move(reply));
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
    _d->requests[number] = {Key(vehicleId, Part(part)), receiver, std::move(reply)};
    return number;
}

void EnginePlans::_refuse(int vehicleId, MAV_MISSION_TYPE part, QObject *receiver, Reply reply)
{
    _endLater(_request(vehicleId, part, receiver, std::move(reply)),
              tr("The engine of DroneHub cannot upload or erase plans yet. Nothing was sent to the vehicle"));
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
