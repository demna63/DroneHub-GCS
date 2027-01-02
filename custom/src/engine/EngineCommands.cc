#include "MAVLinkLib.h"          // before the engine, as in all files that need both (engine.cmake)

#include <asio/steady_timer.hpp>

#include "EngineParts.h"
#include "Modes.h"

#include "AppMessages.h"
#include "EngineCommands.h"
#include "EngineHost.h"
#include "EngineParams.h"
#include "EnginePlans.h"
#include "FirmwarePlugin.h"
#include "GeoFenceManager.h"
#include "MissionManager.h"
#include "MultiVehicleManager.h"
#include "ParameterManager.h"
#include "QGCLoggingCategory.h"
#include "RallyPointManager.h"
#include "Vehicle.h"

#include <QtCore/QMetaObject>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <map>
#include <optional>
#include <tuple>
#include <utility>
#include <variant>

QGC_LOGGING_CATEGORY(EngineCommandsLog, "DroneHub.EngineCommands")

namespace {

using How = dh::Commands::How;

constexpr float kEmergencyStop = 21196;         ///< param2 of MAV_CMD_COMPONENT_ARM_DISARM
constexpr auto kLooksEvery = std::chrono::milliseconds(100);
/// A vehicle that is just back says in a second or two that it is the same one. Longer than this, and the pilot has to read why
constexpr auto kSaysWhoItIs = std::chrono::seconds(10);

/// All digits that the value has: two that are not the same never look the same
std::string numberText(const dh::Params::Param &param)
{
    return std::visit([](auto value) {
        char text[64];
        const auto end = std::to_chars(text, text + sizeof(text), value);
        return std::string(text, end.ptr);
    }, param.value.value);
}

/// For the user, who has to agree to them, and back to the engine as they are
std::vector<std::string> linesOf(const dh::Params::ArmCheck &check)
{
    std::vector<std::string> lines;
    for (const auto &one : check.changed) {
        if (one.confirm) {
            lines.push_back(one.name + ": " + (one.before ? numberText(*one.before) : "new") + " -> " + (one.now ? numberText(*one.now) : "gone"));
        }
    }
    return lines;
}

bool isArmed(const dh::Engine::Vehicle &vehicle)
{
    return (vehicle.baseMode & MAV_MODE_FLAG_SAFETY_ARMED) != 0;
}

}  // namespace

struct EngineCommands::Result
{
    How how = How::NotSent;
    int answer = -1;                ///< MAV_RESULT, or below 0
    QStringList said{};             ///< why not, in the words of the vehicle
    dh::Commands::Why why{};        ///< the same, of the engine. The user reads it when the vehicle has said nothing
    bool leftArmed = false;         ///< the takeoff has failed, and the vehicle is armed
    std::vector<std::string> toConfirm{};
    std::vector<int> gone{};        ///< MAV_MISSION_TYPE: that these parts are not there any more is all that is wrong
    bool checked = true;            ///< the check before arming has not failed
    bool startsMission = false;
    bool otherModeNow = false;      ///< armed, but the mission cannot be started any more
    /// What the check before arming has found, for its own words
    struct Found
    {
        dh::Params::Reason parameters = dh::Params::Reason::None;
        std::vector<std::pair<dh::MissionPart, dh::Missions::Cause>> plan{};
    };
    Found found{};

    static Result of(const dh::Commands::Result &from)
    {
        QStringList said;
        for (const std::string &reason : from.reasons) {
            said.append(QString::fromStdString(reason));
        }
        if (!from.why.empty()) {
            qCInfo(EngineCommandsLog) << "not done:" << from.why.c_str();
        }
        return {.how = from.how, .answer = from.result ? int(*from.result) : -1, .said = said, .why = from.why, .leftArmed = from.leftArmed,
                .toConfirm = from.toConfirm};
    }

    /// Only on the thread of the screen: the language may change there
    QString text() const
    {
        if (otherModeNow) {
            return tr("The vehicle is armed, but the mission was not started: its flight mode has changed.");
        }
        QString text = said.join(QStringLiteral("; "));
        if (text.isEmpty() && why.reason == dh::Commands::Reason::CheckFailed) {
            text = foundText();
        }
        if (text.isEmpty()) {
            text = causeText(int(why.reason));
        }
        if (text.isEmpty() && !leftArmed) {             // then the engine says only that
            text = QString::fromStdString(why);
        }
        return !leftArmed ? text : text.isEmpty() ? tr("The vehicle stays armed") : tr("%1. The vehicle stays armed").arg(text);
    }

    /// Empty: one of the reasons has no text, and then the user must not read only the others
    QString foundText() const
    {
        QStringList texts;
        if (found.parameters != dh::Params::Reason::None) {
            texts.append(EngineParams::causeText(int(found.parameters)));
        }
        for (const auto &[part, cause] : found.plan) {
            const QString text = EnginePlans::causeText(int(cause.reason), cause.item.value_or(-1), cause.result ? int(*cause.result) : -1);
            texts.append(text.isEmpty() ? text : QStringLiteral("%1: %2").arg(EnginePlans::partName(int(part)), text));
        }
        return texts.contains(QString()) ? QString() : texts.join(QStringLiteral("; "));
    }
};

/// Made, used and deleted on the thread of the engine: dh::Commands holds it
struct EngineCommands::OnEngine : std::enable_shared_from_this<EngineCommands::OnEngine>
{
    struct Check
    {
        uint8_t systemId;
        dh::Commands::Answer answer;
        std::optional<std::chrono::steady_clock::time_point> notKnownSince{};   ///< the first answer that it is not known which vehicle this is
        bool asked = false;                 ///< it has an answer that was none, and is asked again: not at once
    };

    explicit OnEngine(EngineParts &itsParts) : parts(itsParts), timer(itsParts.loop) {}

    /// The app reads the parameters itself, so the engine has none of its own before it is asked. Not in flight
    void reads(uint8_t systemId)
    {
        const auto vehicle = parts.engine.vehicle(systemId);
        const dh::Params::State state = parts.params.status(systemId).state;
        if (vehicle && !isArmed(*vehicle) && (state == dh::Params::State::None || state == dh::Params::State::Incomplete)) {
            parts.params.load(systemId);
        }
    }

    /// dh::Commands waits for the answer only so long, and takes a later one for what it is
    void check(uint8_t systemId, dh::Commands::Answer answer)
    {
        failed[systemId] = false;
        gone[systemId].clear();
        found[systemId] = {};
        reads(systemId);
        waiting.push_back({systemId, std::move(answer)});
        if (waiting.size() == 1) {
            look();
        }
    }

    /// Whether the parameters are being read. `tell` is called when that is another number than before
    std::optional<dh::Commands::Reading> reading(uint8_t systemId, const std::function<void(int id, int number, int read, int count)> &tell)
    {
        std::optional<dh::Commands::Reading> now;
        if (const auto status = parts.params.status(systemId); status.state == dh::Params::State::Loading) {
            now = {.known = status.known, .count = status.count};
        }
        const std::tuple shown{numbers[systemId], now ? int(now->known) : 0, now ? int(now->count) : 0};
        if (std::exchange(told[systemId], shown) != shown) {
            std::apply(tell, std::tuple_cat(std::tuple(int(systemId)), shown));
        }
        return now;
    }

    void look()
    {
        std::vector<Check> ready;
        std::erase_if(waiting, [&](Check &one) {
            if (parts.params.status(one.systemId).state == dh::Params::State::Loading || std::exchange(one.asked, false)) {
                return false;
            }
            ready.push_back(std::move(one));
            return true;
        });
        for (Check &one : ready) {
            asks(std::move(one));
        }
        if (waiting.empty()) {
            return;
        }
        timer.expires_after(kLooksEvery);
        timer.async_wait([self = weak_from_this()](const asio::error_code &error) {
            if (const auto alive = self.lock(); alive && !error) {
                alive->look();
            }
        });
    }

    /// The plan comes last: that it is right counts only for a while. Both are asked, whatever the first one says
    void asks(Check one)
    {
        parts.params.checkBeforeArm(one.systemId, [self = weak_from_this(), one](const dh::Params::ArmCheck &params) {
            const auto alive = self.lock();
            if (!alive) {
                return;
            }
            // The vehicle is just back. First it is asked whether it is the same one, then its list is read again, and only then
            // can anybody say what has changed since it was lost. Whoever arms in these seconds waits for that like for any list
            // that is being read, and is not told to try again. A vehicle that does not say who it is: that is said after a while
            const auto now = std::chrono::steady_clock::now();
            const bool notKnown = params.why.reason == dh::Params::Reason::NotIdentified
                && now - one.notKnownSince.value_or(now) < kSaysWhoItIs;
            if (!params.ok && (params.why.reason == dh::Params::Reason::BeingRead || notKnown)) {
                Check again = one;
                again.notKnownSince = one.notKnownSince.value_or(now);
                again.asked = true;
                alive->waiting.push_back(std::move(again));
                if (alive->waiting.size() == 1) {
                    alive->look();
                }
                return;
            }
            alive->parts.missions.checkBeforeArm(one.systemId, [self, one, params](const dh::Missions::Checked &plan) {
                const auto still = self.lock();
                if (!still) {
                    return;
                }
                std::string why = params.ok ? "" : "parameters: " + params.why;
                why += (why.empty() || plan.why.empty() ? "" : "; ") + plan.why;
                const bool ok = params.ok && plan.ok;
                still->failed[one.systemId] = !ok;
                const bool onlyGone = params.ok && std::all_of(plan.causes.begin(), plan.causes.end(), [](const auto &cause) {
                    return cause.second.reason == dh::Missions::Cause::Reason::Gone;
                });
                still->found[one.systemId] = {params.ok ? dh::Params::Reason::None : params.why.reason, plan.causes};
                std::vector<int> &missing = still->gone[one.systemId];
                missing.clear();
                for (const auto &[part, cause] : plan.causes) {
                    if (onlyGone) {
                        missing.push_back(int(part));
                    }
                }
                one.answer(ok, why, linesOf(params));
            });
        });
    }

    EngineParts &parts;
    asio::steady_timer timer;
    std::vector<Check> waiting;             ///< until the parameters are read
    std::map<uint8_t, bool> failed;         ///< the last check
    std::map<uint8_t, std::vector<int>> gone;       ///< Result::gone of the last check
    std::map<uint8_t, Result::Found> found;         ///< of the last check
    std::map<uint8_t, int> numbers;         ///< Request::number of the last order
    std::map<uint8_t, std::tuple<int, int, int>> told;      ///< the last number, and what was read of how many
};

EngineCommands::EngineCommands(EngineHost &host, QObject *parent)
    : QObject(parent)
    , _host(host)
{
    (void) connect(&_host, &EngineHost::stateChanged, this, &EngineCommands::_hostChanged);
    (void) connect(&_host, &EngineHost::answersChanged, this, &EngineCommands::_answersChanged);
}

EngineCommands::~EngineCommands() = default;

bool EngineCommands::gives() const
{
    return _host.state() != EngineHost::State::Off;
}

void EngineCommands::_hostChanged()
{
    if (_host.state() != EngineHost::State::Running) {
        _requests.clear();
        _changes();
        return;
    }
    (void) _host.post([this](EngineParts &parts) {
        const auto onEngine = std::make_shared<OnEngine>(parts);
        _onEngine = onEngine;
        parts.commands.explain();
        // The only one who holds it in the end is `parts`, so it goes on this thread
        parts.commands.checkBy([onEngine](uint8_t systemId, dh::Commands::Answer answer) { onEngine->check(systemId, std::move(answer)); });
        parts.commands.readingBy([this, onEngine](uint8_t systemId) { return onEngine->reading(systemId, [this](int id, int number, int read, int count) {
            (void) QMetaObject::invokeMethod(this, [this, id, number, read, count]() { _reads(id, number, read, count); }, Qt::QueuedConnection);
        }); });
        parts.commands.onEvent([this](const dh::Commands::Event &event) {
            using Kind = dh::Commands::Event::Kind;
            (void) QMetaObject::invokeMethod(this, [id = int(event.systemId), kind = event.kind]() {
                switch (kind) {
                case Kind::ArmedAgain:
                    QGC::showAppMessage(tr("Vehicle %1 is armed again, just after it was disarmed. Disarm it, if you did not want that.").arg(id));
                    break;
                case Kind::ModeReverted:
                    QGC::showAppMessage(tr("Vehicle %1 has left the flight mode that you have just chosen. Look at its mode.").arg(id));
                    break;
                case Kind::StaysInTakeoff:
                    QGC::showAppMessage(tr("Vehicle %1 is still in the mode Takeoff: the next arming makes it take off.").arg(id));
                    break;
                case Kind::ArmedChanged:        // QGC shows these itself
                case Kind::ModeChanged:
                    break;
                }
            }, Qt::QueuedConnection);
        });
    });
    MultiVehicleManager *const vehicles = MultiVehicleManager::instance();
    (void) connect(vehicles, &MultiVehicleManager::vehicleAdded, this, &EngineCommands::_watch, Qt::UniqueConnection);
    (void) connect(vehicles, &MultiVehicleManager::vehicleRemoved, this, &EngineCommands::_removed, Qt::UniqueConnection);
}

void EngineCommands::_removed(Vehicle *vehicle)
{
    _newer(vehicle->id(), "the vehicle is gone");
}

/// After those of the app, or a weak radio would carry both lists at once. So the first arming need not wait for them
void EngineCommands::_watch(Vehicle *vehicle)
{
    const auto reads = [this, id = uint8_t(vehicle->id())](bool ready) {
        if (ready) {
            (void) _host.post([this, id](EngineParts &) {
                if (const auto onEngine = _onEngine.lock()) {
                    onEngine->reads(id);
                }
            });
        }
    };
    (void) connect(vehicle->parameterManager(), &ParameterManager::parametersReadyChanged, this, reads);
    reads(vehicle->parameterManager()->parametersReady());
}

bool EngineCommands::_post(std::function<void(EngineParts &)> work, std::function<void(const Result &)> late)
{
    if (_host.postOrder(std::move(work), [this, late = std::move(late)]() {
            (void) QMetaObject::invokeMethod(this, [late]() {
                Result result;
                result.how = How::NotSent;
                result.said = {tr("The engine has come to it too late. Give the order again")};
                late(result);
            }, Qt::QueuedConnection);
        })) {
        return true;
    }
    if (_host.state() == EngineHost::State::Running) {
        QGC::showAppMessage(tr("The order was not sent: the engine does not answer."));
        return false;
    }
    const QString error = _host.error();
    QGC::showAppMessage(tr("The order was not sent: the engine has stopped. %1").arg(error));
    qCWarning(EngineCommandsLog) << "an order was not sent, the engine does not run:" << error;
    return false;
}

/// A check that is open would go on when the engine does, and arm. What was already sent is not known
void EngineCommands::_answersChanged()
{
    if (_host.answers() || _host.state() != EngineHost::State::Running) {
        return;
    }
    const QList<Request> all = _requests.values();
    for (const Request &one : all) {
        if (!one.checking) {
            continue;                   // the user reads a question. His answer begins anew
        }
        (void) _host.post([id = uint8_t(one.vehicleId)](EngineParts &parts) { parts.commands.newer(id, "the engine did not answer"); });
        Result result;
        result.how = How::Unknown;
        result.said = {tr("The engine does not answer")};
        _armEnded(one.vehicleId, one.number, std::move(result));
    }
}

bool EngineCommands::orderCommand(Vehicle *vehicle, int command, float param1, float param2, float param3)
{
    if (!gives()) {
        return false;
    }
    switch (command) {
    case MAV_CMD_COMPONENT_ARM_DISARM:
        if (param1 == 0 && param2 == kEmergencyStop) {
            _newer(vehicle->id(), "the emergency stop");
            return false;
        }
        if (param2 != 0) {
            QGC::showAppMessage(tr("Not sent: the engine neither arms nor disarms a vehicle against its own checks."));
        } else if (param1 == 0) {
            _disarm(vehicle);
        } else {
            _begin(vehicle, What::Arm, 0, {});
        }
        return true;
    case MAV_CMD_DO_SET_MODE:
        // As the vehicle says it in HEARTBEAT: px4_custom_mode.h
        return orderMode(vehicle, vehicle->px4Firmware() ? uint32_t(param2) << 16 | uint32_t(param3) << 24 : uint32_t(param2));
    // These change the mode, too, and go the way of QGC
    case MAV_CMD_DO_REPOSITION:
    case MAV_CMD_DO_ORBIT:
    case MAV_CMD_DO_FIGURE_EIGHT:
    case MAV_CMD_MISSION_START:
    case MAV_CMD_NAV_TAKEOFF:
    case MAV_CMD_NAV_LAND:
    case MAV_CMD_NAV_RETURN_TO_LAUNCH:
        _newer(vehicle->id(), "a newer command");
        return false;
    default:
        return false;
    }
}

bool EngineCommands::orderMode(Vehicle *vehicle, uint32_t customMode)
{
    if (!gives()) {
        return false;
    }
    if (_requests.contains(vehicle->id()) && _requests[vehicle->id()].what != What::Arm) {
        _drop(vehicle->id());           // the takeoff ends by itself in the engine, the mission does not
        (void) _host.post([id = uint8_t(vehicle->id())](EngineParts &parts) { parts.commands.newer(id, "a newer command: another mode"); });
    }
    const QString label = vehicle->firmwarePlugin()->flightMode(MAV_MODE_FLAG_CUSTOM_MODE_ENABLED, customMode);
    const auto ends = [this, to = QPointer(vehicle), label](const Result &result) {
        if (result.how == How::Replaced || !to) {
            return;
        }
        if (result.how != How::Done) {
            QGC::showAppMessage(tr("The vehicle has not changed to the flight mode %1. %2").arg(label, result.text()).trimmed());
        }
        _said(to, MAV_CMD_DO_SET_MODE, result);
    };
    (void) _post([this, ends, id = uint8_t(vehicle->id()), customMode](EngineParts &parts) {
        const auto done = [this, ends](const dh::Commands::Result &ended) {
            (void) QMetaObject::invokeMethod(this, [ends, result = Result::of(ended)]() { ends(result); }, Qt::QueuedConnection);
        };
        const auto vehicleNow = parts.engine.vehicle(id);
        const auto mode = vehicleNow ? dh::modeOf(vehicleNow->autopilot, vehicleNow->type, MAV_MODE_FLAG_CUSTOM_MODE_ENABLED, customMode) : std::nullopt;
        parts.commands.setMode(id, mode ? mode->name : "", done);
    }, ends);
    return true;
}

bool EngineCommands::orderHold(Vehicle *vehicle)
{
    uint8_t base = 0;
    uint32_t hold = 0;
    // The others do it by the mode anyway
    if (!gives() || !vehicle->px4Firmware() || !vehicle->firmwarePlugin()->setFlightMode(vehicle->pauseFlightMode(), &base, &hold)) {
        return false;
    }
    return orderMode(vehicle, hold);
}

bool EngineCommands::orderTakeoff(Vehicle *vehicle, double height)
{
    if (!gives() || vehicle->armed()) {
        return false;
    }
    if (vehicle->apmFirmware()) {
        const double least = vehicle->minimumTakeoffAltitudeMeters();
        height = height > least ? height : least;       // NaN: the least
    }
    _begin(vehicle, What::TakeOff, height, {});
    return true;
}

bool EngineCommands::orderMission(Vehicle *vehicle)
{
    if (!gives() || vehicle->armed()) {
        return false;                   // only the mode, and that comes here
    }
    _begin(vehicle, What::Mission, 0, {});
    return true;
}

void EngineCommands::_begin(Vehicle *vehicle, What what, double height, std::vector<std::string> agreed)
{
    const int vehicleId = vehicle->id();
    if (const auto open = _requests.constFind(vehicleId); open != _requests.cend() && open->checking) {
        QGC::showAppMessage(tr("The vehicle is being checked before arming already."));
        return;
    }
    if (vehicle->missionManager()->inProgress() || vehicle->geoFenceManager()->inProgress() || vehicle->rallyPointManager()->inProgress()) {
        QGC::showAppMessage(tr("Not armed: the plan is being transferred. Arm the vehicle when that is finished."));
        return;
    }
    const int number = ++_numbers;
    const bool posted = _post([this, id = uint8_t(vehicleId), number, what, height, agreed = std::move(agreed)](EngineParts &parts) {
        const auto ends = [this, id, number](Result result) {
            (void) QMetaObject::invokeMethod(this, [this, id, number, result = std::move(result)]() { _armEnded(id, number, result); }, Qt::QueuedConnection);
        };
        const auto modes = parts.commands.modes(id);
        if (modes.empty()) {
            // Who has armed it could not bring it back
            Result unknown;
            const std::string why = parts.commands.whyNotThisKind(id);
            unknown.why = why.empty() ? dh::Commands::Why(dh::Commands::Reason::UnknownModes, "the modes of this vehicle are not known")
                                      : dh::Commands::Why(dh::Commands::Reason::OtherKind, why);
            if (!why.empty()) {
                qCWarning(EngineCommandsLog) << why.c_str();
            }
            return ends(std::move(unknown));
        }
        if (const auto onEngine = _onEngine.lock()) {
            onEngine->numbers[id] = number;
            onEngine->gone[id].clear();         // the engine can refuse before it checks, and then that is the reason
        }
        const auto done = [this, id, what, ends, &parts](const dh::Commands::Result &ended) {
            Result result = Result::of(ended);
            const auto onEngine = _onEngine.lock();
            result.checked = onEngine && !onEngine->failed[id];
            if (onEngine && result.how == How::NotSent) {
                result.gone = onEngine->gone[id];
                result.found = onEngine->found[id];
            }
            const auto now = parts.engine.vehicle(id);
            if (what == What::Mission && now && result.how == How::Done && now->autopilot == MAV_AUTOPILOT_ARDUPILOTMEGA) {
                const auto guided = dh::modeNamed(now->autopilot, now->type, "guided");
                result.startsMission = isArmed(*now) && guided && now->customMode == guided->customMode;
                if (!result.startsMission) {
                    result.how = How::Replaced;
                    result.otherModeNow = true;
                }
            }
            ends(std::move(result));
        };
        switch (what) {
        case What::Arm:
            return parts.commands.arm(id, done, agreed);
        case What::TakeOff:
            return parts.commands.takeoff(id, float(height), done, agreed);
        case What::Mission: {
            // ArduPilot starts it with a command of its own, a PX4 with the arming
            const auto now = parts.engine.vehicle(id);
            const bool px4 = now && now->autopilot == MAV_AUTOPILOT_PX4;
            const std::optional<dh::Mode> wanted = now ? dh::modeNamed(now->autopilot, now->type, px4 ? "mission" : "guided") : std::nullopt;
            if (now && wanted && now->customMode == wanted->customMode) {
                return parts.commands.arm(id, done, agreed);
            }
            return parts.commands.setMode(id, px4 ? "mission" : "guided", [this, id, number, done, ends, agreed](const dh::Commands::Result &ended) {
                if (ended.how != How::Done) {
                    return ends(Result::of(ended));
                }
                // The user may have changed his mind meanwhile, and only the other thread knows it
                (void) QMetaObject::invokeMethod(this, [this, id, number, done, agreed]() {
                    if (const auto open = _requests.constFind(id); open != _requests.cend() && open->number == number) {
                        (void) _post([id, done, agreed](EngineParts &there) { there.commands.arm(id, done, agreed); },
                                     [this, id, number](const Result &result) { _armEnded(id, number, result); });
                    }
                }, Qt::QueuedConnection);
            });
        }
        }
    }, [this, vehicleId, number](const Result &result) { _armEnded(vehicleId, number, result); });
    if (posted) {
        _requests[vehicleId] = {vehicleId, vehicle, what, height, number, true, 0, 0, {}, {}};
        _changes();
    }
}

void EngineCommands::_reads(int vehicleId, int number, int read, int count)
{
    const auto open = _requests.find(vehicleId);
    if (open == _requests.end() || open->number != number || !open->checking) {
        return;
    }
    open->parametersRead = read;
    open->parametersCount = count;
    _changes();
}

void EngineCommands::_armEnded(int vehicleId, int number, Result result)
{
    const auto open = _requests.find(vehicleId);
    if (open == _requests.end() || open->number != number) {
        return;                         // it was cancelled
    }
    if (result.checked && result.how == How::NotSent && !result.toConfirm.empty()) {
        open->checking = false;
        open->toConfirm = result.toConfirm;
        qCInfo(EngineCommandsLog) << "not armed before the user agrees:" << toConfirm();
        _changes();
        return;
    }
    if (result.how == How::NotSent && !result.gone.empty()) {
        open->checking = false;
        open->toConfirm.clear();
        open->gone = result.gone;
        qCInfo(EngineCommandsLog) << "not armed before the user agrees, not in the vehicle any more:" << gone();
        _changes();
        return;
    }
    const Request request = _requests.take(vehicleId);
    _changes();
    if (!request.vehicle) {
        return;
    }
    if (result.startsMission) {
        request.vehicle->sendMavCommand(request.vehicle->defaultComponentId(), MAV_CMD_MISSION_START, true /* showError */);
    } else if (result.how != How::Done) {
        const QString text = request.what == What::Arm ? tr("The vehicle was not armed. %1")
                           : request.what == What::TakeOff ? tr("The takeoff has not succeeded. %1") : tr("The mission was not started. %1");
        // "Unknown": it may be armed all the same
        QGC::showAppMessage((result.how == How::Unknown ? tr("It is not known whether the vehicle is armed: look at it. %1") : text).arg(result.text()).trimmed());
    }
    _said(request.vehicle, MAV_CMD_COMPONENT_ARM_DISARM, result);
}

void EngineCommands::_disarm(Vehicle *vehicle)
{
    _drop(vehicle->id());
    const auto ends = [this, to = QPointer(vehicle)](const Result &result) {
        if (!to || result.how == How::Replaced) {
            return;
        }
        if (result.how != How::Done) {
            QGC::showAppMessage(tr("The vehicle was not disarmed. %1").arg(result.text()).trimmed());
        }
        _said(to, MAV_CMD_COMPONENT_ARM_DISARM, result);
    };
    (void) _post([this, ends, id = uint8_t(vehicle->id())](EngineParts &parts) {
        parts.commands.disarm(id, [this, ends](const dh::Commands::Result &ended) {
            (void) QMetaObject::invokeMethod(this, [ends, result = Result::of(ended)]() { ends(result); }, Qt::QueuedConnection);
        });
    }, ends);
}

/// Who in the app waits for the end of such a command hears it as from the queue of QGC
void EngineCommands::_said(Vehicle *vehicle, int command, const Result &result)
{
    const bool done = result.how == How::Done;
    const bool answered = done || result.answer >= 0;
    emit vehicle->mavCommandResult(vehicle->id(), vehicle->defaultComponentId(), command,
                                   done ? int(MAV_RESULT_ACCEPTED) : result.answer > 0 ? result.answer : int(MAV_RESULT_FAILED),
                                   answered ? int(Vehicle::MavCmdResultCommandResultOnly) : int(Vehicle::MavCmdResultFailureNoResponseToCommand));
}

void EngineCommands::_newer(int vehicleId, const char *why)
{
    _drop(vehicleId);
    (void) _host.post([id = uint8_t(vehicleId), why](EngineParts &parts) { parts.commands.newer(id, why); });
}

void EngineCommands::_drop(int vehicleId)
{
    if (_requests.remove(vehicleId)) {
        _changes();
    }
}

/// The question that the user reads does not give way to another one: his finger may be on its way to the button
void EngineCommands::_changes()
{
    const auto isOpen = [this](int id) {
        const auto one = _requests.constFind(id);
        return one != _requests.cend() && !one->checking;
    };
    if (!isOpen(_asks)) {
        _asks = 0;
        const Request *const first = _shown();
        _asks = first && !first->checking ? first->vehicleId : 0;
    }
    emit changed();
}

const EngineCommands::Request *EngineCommands::_shown() const
{
    if (const auto asked = _requests.constFind(_asks); _asks != 0 && asked != _requests.cend()) {
        return &*asked;
    }
    // Who has to decide comes before who only has to wait
    const Request *first = nullptr;
    for (const Request &one : _requests) {
        if (!first || (first->checking && !one.checking) || (first->checking == one.checking && one.number < first->number)) {
            first = &one;
        }
    }
    return first;
}

int EngineCommands::vehicleId() const
{
    const Request *const one = _shown();
    return one ? one->vehicleId : 0;
}

int EngineCommands::number() const
{
    const Request *const one = _shown();
    return one ? one->number : 0;
}

bool EngineCommands::checking() const
{
    const Request *const one = _shown();
    return one && one->checking;
}

/// For the user. Empty: there is none
QString EngineCommands::causeText(int reason)
{
    using Reason = dh::Commands::Reason;
    switch (Reason(reason)) {
    case Reason::None:
        break;
    case Reason::NoVehicle:
        return tr("The engine has not heard this vehicle");
    case Reason::NotHeardLately:
        return tr("The vehicle has not been heard for some seconds, so it is not known how it is now");
    case Reason::Lost:
        return tr("The connection to the vehicle is lost");
    case Reason::LinkRefuses:
        return tr("Nothing could be sent over the link");
    case Reason::StillOpen:
        return tr("The same command is still waiting for its answer");
    case Reason::MayStillArrive:
        return tr("The command before may still reach the vehicle. Try again in some seconds");
    case Reason::TooMany:
        return tr("Too many commands are waiting for an answer");
    case Reason::NotAllowed:
        return tr("The engine never sends this command");
    case Reason::Newer:
        return tr("A newer command has replaced it");
    case Reason::StoodStill:
        return tr("The engine did not answer for some seconds, and the command is not repeated. Look at the vehicle");
    case Reason::NoAnswer:
        return tr("The vehicle does not answer");
    case Reason::NoAnswerMayArrive:
        return tr("The vehicle does not answer. The command may still reach it");
    case Reason::AnswerToOlder:
        return tr("The answer is perhaps to the command before. This one may still reach the vehicle");
    case Reason::NotDone:
        return tr("The vehicle has accepted the command, but does not do it");
    case Reason::NotShown:
        return tr("The vehicle does not show whether it has done it");
    case Reason::RefusedNotShown:
        return tr("The vehicle has refused it, but does not show how it is now");
    case Reason::SaysNothingMore:
        return tr("The vehicle has begun, and says nothing more");
    case Reason::InTheAir:
        return tr("The vehicle is in the air");
    case Reason::OtherKind:
        return tr("The vehicle says that it is a multicopter, but its flight modes are those of another kind of vehicle.");
    case Reason::UnknownModes:
        return tr("The engine does not know the flight modes of this vehicle, so it could not bring it back.");
    case Reason::NoSuchMode:
        return tr("The engine does not know this flight mode of the vehicle");
    case Reason::ModeCannotBeSet:
        return tr("This flight mode cannot be chosen from here");
    case Reason::OtherMode:
        return tr("Another flight mode was chosen meanwhile");
    case Reason::ArmedByOther:
        return tr("Somebody else has armed the vehicle");
    case Reason::DisarmedAgain:
        return tr("The vehicle is disarmed again");
    case Reason::InModeTakeoff:
        return tr("The vehicle is in the mode Takeoff: when it is armed, it takes off. Choose another mode first");
    case Reason::BeingArmed:
        return tr("The vehicle is being armed already");
    case Reason::NobodyChecks:
        return tr("It cannot be checked whether the plan in the vehicle is the one that you know");
    case Reason::CheckFailed:
        return tr("The check before arming has failed");
    case Reason::CheckSilent:
        return tr("The check before arming does not end");
    case Reason::NoParameters:
        return tr("The parameters of the vehicle do not come any more, so they could not be checked");
    case Reason::ToConfirm:
        return tr("Something has changed in the vehicle, and you have to agree to it first");
    case Reason::OnlyMulticopter:
        return tr("Only a multicopter takes off this way");
    case Reason::WrongHeight:
        return tr("The height must be more than 0 m");
    case Reason::ArmedAlready:
        return tr("The vehicle is armed already");
    case Reason::ArmedUnknown:
        return tr("It is not known yet whether the vehicle is armed");
    case Reason::SeaLevelUnknown:
        return tr("The height of the vehicle above the sea is not known");
    case Reason::DisarmedOnGround:
        return tr("The vehicle was disarmed before it left the ground");
    case Reason::NotSeenRising:
        return tr("The vehicle is armed, but does not show that it has left the ground");
    }
    return {};
}

QString EngineCommands::title() const
{
    const Request *const one = _shown();
    if (!one) {
        return {};
    }
    return one->what == What::Arm ? tr("Arming") : one->what == What::TakeOff ? tr("Takeoff") : tr("Start of the mission");
}

int EngineCommands::parametersRead() const
{
    const Request *const one = _shown();
    return one && one->checking ? one->parametersRead : 0;
}

int EngineCommands::parametersCount() const
{
    const Request *const one = _shown();
    return one && one->checking ? one->parametersCount : 0;
}

QStringList EngineCommands::toConfirm() const
{
    QStringList lines;
    if (const Request *const one = _shown()) {
        for (const std::string &line : one->toConfirm) {
            lines.append(QString::fromStdString(line));
        }
    }
    return lines;
}

void EngineCommands::confirm(int number)
{
    const Request *const one = _shown();
    if (!one || one->number != number || one->checking || !one->vehicle || !one->gone.empty()) {
        return;
    }
    const Request agreed = *one;
    _begin(agreed.vehicle, agreed.what, agreed.height, agreed.toConfirm);
}

void EngineCommands::confirmGone(int number)
{
    const Request *const one = _shown();
    if (!one || one->number != number || one->checking || !one->vehicle || one->gone.empty() || missionGone()) {
        return;
    }
    const Request agreed = *one;
    (void) _host.post([id = uint8_t(agreed.vehicleId), missing = agreed.gone](EngineParts &there) {
        for (const int part : missing) {
            // When it is there again, or cannot be written down, the next check says so
            if (const std::string why = there.missions.confirmGone(id, dh::MissionPart(part)); !why.empty()) {
                qCWarning(EngineCommandsLog) << "that a part of the plan is gone was not taken over:" << why.c_str();
            }
        }
    });
    _begin(agreed.vehicle, agreed.what, agreed.height, {});     // it says so when the engine does not run
}

QStringList EngineCommands::gone() const
{
    QStringList names;
    if (const Request *const one = _shown()) {
        for (const int part : one->gone) {
            names.append(EnginePlans::partName(part));
        }
    }
    return names;
}

bool EngineCommands::missionGone() const
{
    const Request *const one = _shown();
    return one && one->what == What::Mission && std::find(one->gone.begin(), one->gone.end(), int(MAV_MISSION_TYPE_MISSION)) != one->gone.end();
}

void EngineCommands::cancel()
{
    if (const Request *const one = _shown()) {
        const int id = one->vehicleId;
        const bool checking = one->checking;
        _drop(id);
        if (checking) {
            (void) _host.post([id = uint8_t(id)](EngineParts &parts) { parts.commands.newer(id, "the user has cancelled it"); });
        }
    }
}
