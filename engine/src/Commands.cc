#include "Commands.h"

#include <utility>

namespace dh {

namespace {

constexpr uint16_t kDisarm = MAV_CMD_COMPONENT_ARM_DISARM;
constexpr uint16_t kSetMode = MAV_CMD_DO_SET_MODE;

bool bringsHome(const Mode &mode) { return mode.name == "rtl" || mode.name == "land"; }

/// A copy that comes late does no harm, so it is sent more often, and does not wait for its turn. ArduCopter has no "hold", but
/// these two
bool isSafe(const Mode &mode) { return bringsHome(mode) || mode.name == "hold" || mode.name == "brake" || mode.name == "loiter"; }

} // namespace

struct Commands::Known
{
    struct Change
    {
        uint32_t from = 0, to = 0;
        Time until;
    };

    std::optional<uint32_t> mode;           ///< of the last HEARTBEAT
    bool flies = false;                     ///< as it says itself
    struct Order
    {
        uint32_t mode = 0;
        uint32_t before = 0;                ///< the mode when it was ordered
        bool home = false;                  ///< to return or to land
    };
    /// Open, by their numbers. More than one only for a moment: a newer one ends the older one, but not when it was not sent
    std::map<int, Order> orders;
    std::optional<uint32_t> ordered() const { return orders.empty() ? std::nullopt : std::optional(orders.rbegin()->second.mode); }
    std::map<uint32_t, Time> late;          ///< modes that we have ordered: until then a copy of that may still come
    std::optional<Change> changed;          ///< by us just now
    std::optional<Time> disarmed;           ///< by us: until then an old arming may still come
};

/// The words of the vehicle as they are. "[...]": something is missing there
class Commands::Texts : public RefusalReasons
{
public:
    Texts(Engine &engine, Reasons::Check check, std::function<Time()> now) : _reasons(engine, std::move(check), std::move(now)) {}

    int watch(uint8_t systemId) override { return _reasons.watch(systemId); }
    void refused(int watch, Found found) override
    {
        _reasons.refused(watch, [found = std::move(found)](const std::vector<Reasons::Reason> &reasons) {
            std::vector<std::string> texts;
            for (const Reasons::Reason &reason : reasons) {
                texts.push_back(reason.whole || reason.text == "[...]" ? reason.text : reason.text + " [...]");
            }
            found(std::move(texts));
        });
    }
    void drop(int watch) override { _reasons.drop(watch); }
    void tick() { _reasons.tick(); }

private:
    Reasons _reasons;
};

Commands::Commands(Engine &engine, RoundTrip &roundTrip, std::function<Time()> now)
    : _engine(engine), _roundTrip(roundTrip), _now(now), _sender(engine, roundTrip, now)
{
    // After the ones of _sender: it has judged the same HEARTBEAT already
    const auto listen = [this](uint32_t id, void (Commands::*what)(const mavlink_message_t &)) {
        _listeners.push_back(_engine.listen({.componentId = MAV_COMP_ID_AUTOPILOT1, .messageId = id, .certain = true},
                                            [this, what](const mavlink_message_t &message, Engine::LinkId) { (this->*what)(message); }));
    };
    listen(MAVLINK_MSG_ID_HEARTBEAT, &Commands::_heartbeat);
    listen(MAVLINK_MSG_ID_EXTENDED_SYS_STATE, &Commands::_landed);
}

Commands::~Commands()
{
    *_alive = false;
    for (const int listener : _listeners) {
        _engine.unlisten(listener);
    }
    for (const int watch : _watches) {
        _reasons->drop(watch);
    }
}

std::vector<Mode> Commands::modes(uint8_t systemId) const
{
    const auto vehicle = _engine.vehicle(systemId);
    if (!vehicle) {
        return {};
    }
    std::vector<Mode> modes = modesOf(vehicle->autopilot, vehicle->type);
    std::erase_if(modes, [](const Mode &mode) { return !mode.canBeSet; });
    return modes;
}

void Commands::disarm(uint8_t systemId, Done done)
{
    // In the air it is refused, and to return or to land must not end with that
    if (const Known &known = _known[systemId]; !known.orders.empty() && !known.orders.rbegin()->second.home) {
        _sender.stop(systemId, kSetMode, "a newer command: to disarm");
    }
    _send({.systemId = systemId, .command = kDisarm, .params = {0}, .most = 5, .isSo = [](const auto &state) { return !state.armed; },
           .newest = true, .evenIfSilent = true},
          [this, systemId, done = std::move(done)](const Result &result) {
              if (result.how == How::Done) {
                  _known[systemId].disarmed = _late(systemId);
              }
              done(result);
          });
}

void Commands::setMode(uint8_t systemId, std::string_view name, Done done)
{
    const auto vehicle = _engine.vehicle(systemId);
    if (!vehicle) {
        return done({.why = Engine::Sent{Engine::Sent::Why::NoVehicle}.text()});
    }
    if (modesOf(vehicle->autopilot, vehicle->type).empty()) {
        return done({.why = "the modes of this vehicle are not known"});
    }
    const auto mode = modeNamed(vehicle->autopilot, vehicle->type, name);
    const auto params = mode ? modeParams(vehicle->autopilot, vehicle->type, *mode) : std::nullopt;
    if (!params) {
        return done({.why = mode ? "this mode cannot be set" : "this vehicle has no such mode"});
    }
    const uint32_t number = mode->customMode;
    Known &known = _known[systemId];
    if (const auto older = known.ordered()) {
        known.late[*older] = _late(systemId);
    }
    known.mode = vehicle->customMode;
    const std::optional<Known::Change> changed = std::exchange(known.changed, {});
    const int order = ++_orders;
    known.orders[order] = {number, vehicle->customMode, bringsHome(*mode)};
    _send({.systemId = systemId, .command = kSetMode, .params = {params->base, params->main, params->sub}, .most = isSafe(*mode) ? 5 : 3,
           .isSo = [number](const auto &state) { return state.mode == number; }, .newest = true, .urgent = isSafe(*mode), .evenIfSilent = bringsHome(*mode)},
          [this, systemId, order, number, changed, done = std::move(done)](const Result &result) {
              Known &now = _known[systemId];
              const uint32_t before = now.orders[order].before;
              now.orders.erase(order);
              if (result.sent > 0) {
                  now.late[number] = _late(systemId);
              }
              if (result.how == How::Done && now.orders.empty() && before != number) {
                  now.changed = Known::Change{before, number, _late(systemId)};
              } else if (result.sent == 0 && !now.changed) {
                  now.changed = changed;            // nothing has happened
              }
              done(result);
          });
}

/// `ended` changes what is known, at once; the user is told when the reasons are there, too
void Commands::_send(CommandSender::Order order, Done done)
{
    const uint8_t systemId = order.systemId;
    const bool disarms = order.command == kDisarm;
    const std::optional<int> watch = _reasons ? std::optional(_reasons->watch(systemId)) : std::nullopt;
    if (watch) {
        _watches.insert(*watch);
    }
    _sender.send(std::move(order), [this, systemId, disarms, watch, done = std::move(done)](const CommandSender::Result &sent) {
        Result result{.how = sent.how, .result = sent.result, .why = sent.why, .sent = sent.sent};
        const auto tell = [this, systemId, disarms, done](Result refused) {
            if (disarms && refused.how == How::Refused && refused.reasons.empty() && _known[systemId].flies) {
                refused.why = "the vehicle is in the air";
            }
            done(refused);
        };
        if (!watch) {
            return tell(std::move(result));
        }
        if (result.how != How::Refused) {
            _watches.erase(*watch);
            _reasons->drop(*watch);
            return tell(std::move(result));
        }
        _reasons->refused(*watch, [this, watch, tell, result](std::vector<std::string> reasons) {
            _watches.erase(*watch);
            Result refused = result;
            refused.reasons = std::move(reasons);
            tell(std::move(refused));
        });
    });
}

void Commands::explain()
{
    _texts = std::make_unique<Texts>(_engine, [this](uint8_t systemId, Reasons::Ended ended) { _check(systemId, std::move(ended)); }, _now);
    _reasons = _texts.get();
}

/// One question for all who wait: what the vehicle says then is for each of them. Not in the air: there it checks nothing
void Commands::_check(uint8_t systemId, Reasons::Ended ended)
{
    if (_known[systemId].flies) {
        return ended(false);
    }
    std::vector<Reasons::Ended> &waiting = _checks[systemId];
    waiting.push_back(std::move(ended));
    if (waiting.size() > 1) {
        return;
    }
    _sender.send({.systemId = systemId, .command = MAV_CMD_RUN_PREARM_CHECKS, .most = 3},
                 [this, systemId, alive = _alive](const CommandSender::Result &result) {
                     const bool accepted = result.how == How::Done;
                     for (const Reasons::Ended &one : std::exchange(_checks[systemId], {})) {
                         one(accepted);
                         if (!*alive) {
                             return;
                         }
                     }
                 });
}

/// Until then what we have sent may still come
Commands::Time Commands::_late(uint8_t systemId) const { return _now() + 2 * _roundTrip.wait(systemId); }

void Commands::_landed(const mavlink_message_t &message)
{
    const uint8_t state = mavlink_msg_extended_sys_state_get_landed_state(&message);
    _known[message.sysid].flies = state == MAV_LANDED_STATE_IN_AIR || state == MAV_LANDED_STATE_TAKEOFF || state == MAV_LANDED_STATE_LANDING;
}

void Commands::_heartbeat(const mavlink_message_t &message)
{
    mavlink_heartbeat_t values;
    mavlink_msg_heartbeat_decode(&message, &values);
    const Time now = _now();
    const uint32_t mode = values.custom_mode;
    const bool armed = (values.base_mode & MAV_MODE_FLAG_SAFETY_ARMED) != 0;
    Known &known = _known[message.sysid];
    std::erase_if(known.late, [now](const auto &one) { return now >= one.second; });

    if (values.autopilot == MAV_AUTOPILOT_ARDUPILOTMEGA && isMulticopter(values.type) && (values.system_status == MAV_STATE_ACTIVE || values.system_status == MAV_STATE_STANDBY)) {
        known.flies = values.system_status == MAV_STATE_ACTIVE;         // it says so all the time, and by EXTENDED_SYS_STATE only when asked
    }

    // A mode that nobody here has ordered: the last wish is not ours. Whether the pilot or the vehicle itself has chosen it,
    // the HEARTBEAT does not say
    if (const auto ordered = known.ordered(); ordered && known.mode && mode != *known.mode && mode != *ordered && !known.late.contains(mode)) {
        _sender.stop(message.sysid, kSetMode, "the mode was changed on the vehicle meanwhile");
    }
    known.mode = mode;

    if (known.changed && now >= known.changed->until) {
        known.changed.reset();
    }
    if (known.changed && mode != known.changed->to) {
        const Known::Change change = *known.changed;
        known.changed.reset();
        const bool hasLanded = values.autopilot == MAV_AUTOPILOT_PX4 && !armed
            && modeOf(values.autopilot, values.type, values.base_mode, change.to).value_or(Mode()).name == "land";
        if (!hasLanded && (mode == change.from || known.late.contains(mode))) {
            _happened.push_back({Event::Kind::ModeReverted, message.sysid, change.to, mode});
        }
    }
    if (known.disarmed && armed) {
        if (now < *known.disarmed) {
            _happened.push_back({.kind = Event::Kind::ArmedAgain, .systemId = message.sysid});
        }
        known.disarmed.reset();
    }
}

void Commands::tick()
{
    const std::shared_ptr<bool> alive = _alive;
    _sender.tick();
    if (!*alive) {
        return;
    }
    if (_texts) {
        _texts->tick();
    }
    if (!*alive) {
        return;
    }
    for (const Event &event : std::exchange(_happened, {})) {
        if (const auto handler = _onEvent) {
            handler(event);
        }
        if (!*alive) {
            return;
        }
    }
}

} // namespace dh
