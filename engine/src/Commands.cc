#include "Commands.h"

#include "Identity.h"
#include "Request.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace dh {

namespace {

constexpr uint16_t kDisarm = MAV_CMD_COMPONENT_ARM_DISARM;
constexpr uint16_t kSetMode = MAV_CMD_DO_SET_MODE;
constexpr uint32_t kPx4Takeoff = 4 << 16 | 2 << 24;
constexpr std::chrono::seconds kOldHeight{3};
constexpr std::chrono::seconds kChecks{60};            ///< the check before arming: over a slow radio the whole list of a PX4 takes its time
constexpr std::chrono::seconds kNoParam{10};           ///< of that, without any parameter while they are read
constexpr std::chrono::seconds kLooksAfter{30};        ///< a takeoff that has broken off, as the app does (Px4Takeoff)
constexpr std::chrono::seconds kRises{15};             ///< from the arming until it has left the ground: the motors start slowly

Commands::Why wouldTakeOff() { return {Commands::Reason::InModeTakeoff, "the vehicle is in the mode Takeoff: armed, it would take off. Choose another mode first"}; }
constexpr int kMostModeQuestions = 5;           ///< for each mode
constexpr std::chrono::milliseconds kAgainModes{1000};
Commands::Why otherMode() { return {Commands::Reason::OtherMode, "another mode was chosen meanwhile"}; }
Commands::Why noVehicle() { return {Commands::Reason::NoVehicle, Engine::Sent{Engine::Sent::Why::NoVehicle}.text()}; }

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
    std::optional<int> arms;                ///< the flow whose order to arm is open: whether an arming is what the user wants is known at its end
    bool armedMeanwhile = false;            ///< while that was open, and in the time of `disarmed`

    std::optional<bool> armed;              ///< of the last HEARTBEAT
    std::map<bool, Time> lateArm;           ///< what we have ordered, to arm or to disarm: until then a change to that is by us
    float seaLevel = 0;                     ///< m, where it is, above the sea
    std::optional<Time> seaLevelAt;

    /// To arm or to take off, from the check to the end
    struct Flow
    {
        enum class Step { Check, Prepare, Arm, TakeOff, Rise };

        int id = 0;
        bool takesOff = false, px4 = false;
        float height = 0;
        Done done{};
        Step step = Step::Check;
        uint32_t before = 0;                ///< the mode when it was ordered
        uint32_t ours = 0;                  ///< the mode in which it takes off
        bool reached = false;               ///< has been in that one
        int sent = 0;
        std::optional<Time> until{};        ///< to leave the ground
        Time began{};
        Time checked{};                     ///< until then the check has to answer
        std::optional<Reading> reading{};   ///< the check reads the parameters
        Time param{};                       ///< when one of them has come, or the reading was first seen
    };
    std::optional<Flow> flow;
    bool goesBack = false;                  ///< Hold is ordered because of `back`
    std::vector<std::string> toConfirm;     ///< what the checks have said, until the user has agreed to all of it

    /// Whether its modes are those of the table (modesDisagree)
    struct Names
    {
        int index = 1;                      ///< the mode that it is asked for
        Request request;
        bool settled = false;               ///< one that the table knows was named, since it was heard first or was lost
        std::string wrong;                  ///< what it has called otherwise. Stays while it is lost: nobody knows better
    };
    Names names;
    std::optional<Time> back;               ///< a PX4 that may still go into the mode Takeoff: not to be left there. Until then at least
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
    listen(MAVLINK_MSG_ID_GLOBAL_POSITION_INT, &Commands::_height);
    listen(MAVLINK_MSG_ID_PARAM_VALUE, &Commands::_param);
    listen(MAVLINK_MSG_ID_AVAILABLE_MODES, &Commands::_modeName);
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
    if (!vehicle || !whyNotThisKind(systemId).empty()) {
        return {};
    }
    std::vector<Mode> modes = modesOf(vehicle->autopilot, vehicle->type);
    std::erase_if(modes, [](const Mode &mode) { return !mode.canBeSet; });
    return modes;
}

void Commands::disarm(uint8_t systemId, Done done)
{
    const std::shared_ptr<bool> alive = _alive;
    _stopFlow(systemId, {Reason::Newer, "a newer command: to disarm"});
    if (!*alive) {
        return;
    }
    // In the air it is refused, and to return or to land must not end with that
    if (const Known &known = _known[systemId]; !known.orders.empty() && !known.orders.rbegin()->second.home) {
        _sender.stop(systemId, kSetMode, {Reason::Newer, "a newer command: to disarm"});
    }
    _known[systemId].lateArm[false] = _late(systemId);
    _send({.systemId = systemId, .command = kDisarm, .params = {0}, .most = 5, .isSo = [](const auto &state) { return !state.armed; },
           .newest = true, .evenIfSilent = true},
          [this, systemId, done = std::move(done)](const Result &result) {
              _known[systemId].lateArm[false] = _late(systemId);
              if (result.how == How::Done) {
                  _known[systemId].disarmed = _late(systemId);
              }
              done(result);
          });
}

void Commands::setMode(uint8_t systemId, std::string_view name, Done done)
{
    const std::shared_ptr<bool> alive = _alive;
    if (const auto known = _known.find(systemId); known != _known.end() && known->second.flow && known->second.flow->takesOff) {
        _stopFlow(systemId, {Reason::Newer, "a newer command: another mode"});
        if (!*alive) {
            return;
        }
    }
    _orderMode(systemId, name, std::move(done));
}

void Commands::newer(uint8_t systemId, const std::string &why)
{
    const auto known = _known.find(systemId);
    if (known == _known.end()) {
        return;
    }
    known->second.changed.reset();          // the next mode is not a return to the one before
    const std::shared_ptr<bool> alive = _alive;
    _stopFlow(systemId, {Reason::Newer, why});
    if (*alive) {
        _sender.stop(systemId, kSetMode, {Reason::Newer, why});
    }
}

void Commands::arm(uint8_t systemId, Done done, std::vector<std::string> agreed)
{
    _begin(systemId, false, 0, std::move(done), std::move(agreed));
}

void Commands::takeoff(uint8_t systemId, float height, Done done, std::vector<std::string> agreed)
{
    _begin(systemId, true, height, std::move(done), std::move(agreed));
}

/// What the vehicle said before the check is known again after it: in _step()
void Commands::_begin(uint8_t systemId, bool takesOff, float height, Done done, std::vector<std::string> agreed)
{
    const auto no = [&done](Why why) { done({.why = std::move(why)}); };
    const auto vehicle = _engine.vehicle(systemId);
    if (!vehicle) {
        return no(noVehicle());
    }
    if (const std::string why = whyNotThisKind(systemId); !why.empty()) {
        return no({Reason::OtherKind, why});
    }
    Known &known = _known[systemId];
    if (known.flow) {
        return no({Reason::BeingArmed, "the vehicle is being armed already"});
    }
    if (!_beforeArm) {
        return no({Reason::NobodyChecks, "nobody can check whether the plan in the vehicle is the one that you know"});
    }
    Known::Flow flow{.id = ++_flows, .takesOff = takesOff, .px4 = vehicle->autopilot == MAV_AUTOPILOT_PX4, .height = height,
                     .before = vehicle->customMode};
    if (flow.px4 && vehicle->customMode == kPx4Takeoff) {
        return no(wouldTakeOff());
    }
    if (takesOff) {
        const auto guided = modeNamed(vehicle->autopilot, vehicle->type, "guided");
        if (!isMulticopter(vehicle->type) || (!flow.px4 && !guided)) {
            return no({Reason::OnlyMulticopter, "only a multicopter takes off this way"});
        }
        if (!std::isfinite(height) || height <= 0) {
            return no({Reason::WrongHeight, "the height must be more than 0 m"});
        }
        if (known.armed.value_or(true)) {
            return no(known.armed ? Why(Reason::ArmedAlready, "the vehicle is armed already") : Why(Reason::ArmedUnknown, "whether the vehicle is armed is not known yet"));
        }
        flow.ours = flow.px4 ? kPx4Takeoff : guided->customMode;
        flow.reached = flow.before == flow.ours;
    }
    flow.done = std::move(done);
    flow.began = _now();
    flow.checked = flow.began + kChecks;
    known.flow = std::move(flow);
    known.flies = known.flies && !takesOff;         // it stands disarmed
    const int id = known.flow->id;
    // A copy: who checks may set another one, or end us
    const BeforeArm check = _beforeArm;
    check(systemId, Answer([this, alive = std::weak_ptr(_alive), systemId, id, agreed = std::move(agreed)](bool ok, const std::string &why, const std::vector<std::string> &toConfirm) {
        const auto lives = alive.lock();
        if (!lives || !*lives) {
            return;
        }
        // Also when nobody waits for this answer any more: the next check does not say it again
        std::vector<std::string> &open = _known[systemId].toConfirm;
        for (const std::string &one : toConfirm) {
            if (std::ranges::find(open, one) == open.end()) {
                open.push_back(one);
            }
        }
        const std::optional<Known::Flow> &now = _known[systemId].flow;
        if (!now || now->id != id || now->step != Known::Flow::Step::Check) {
            return;
        }
        if (!ok) {
            return _endFlow(systemId, {.why = {Reason::CheckFailed, why.empty() ? "the check before arming has failed" : why}, .toConfirm = open});
        }
        if (!std::ranges::all_of(open, [&agreed](const auto &one) { return std::ranges::find(agreed, one) != agreed.end(); })) {
            std::string all;
            for (const std::string &one : open) {
                all += (all.empty() ? "" : "; ") + one;
            }
            return _endFlow(systemId, {.why = {Reason::ToConfirm, "to be confirmed first, it has changed: " + all}, .toConfirm = open});
        }
        open.clear();
        _step(systemId, id);
    }));
}

/// The computer slept, or something held this thread, and since then nobody was asked. Somebody may stand beside the vehicle by now.
/// What only waits to be seen is not meant: nothing more is sent of it
bool Commands::_isFromBefore(const Known &known) const
{
    using Step = Known::Flow::Step;
    return known.flow && _ticked && _now() - *_ticked >= CommandSender::Config().standstill && known.flow->began <= *_ticked
        && (known.flow->step == Step::Check || (known.flow->takesOff && (known.flow->step == Step::Prepare || known.flow->step == Step::Arm)));
}

void Commands::_endsOld(uint8_t systemId)
{
    Known &known = _known[systemId];
    const Why why(Reason::StoodStill, "the program stood still, and nothing more is sent of it");
    const bool sent = known.flow->step != Known::Flow::Step::Check;
    if (sent) {
        for (const uint16_t command : {kDisarm, uint16_t(MAV_CMD_NAV_TAKEOFF), kSetMode}) {
            _sender.stop(systemId, command, why);
        }
    }
    _endFlow(systemId, {.how = sent ? How::Unknown : How::NotSent, .why = why, .leftArmed = sent && known.armed == true});
}

/// The next one. Not when somebody has chosen another mode since the last one, or the vehicle is armed by somebody else
void Commands::_step(uint8_t systemId, int id)
{
    using Step = Known::Flow::Step;
    Known &known = _known[systemId];
    Known::Flow &flow = *known.flow;
    // An answer may come before tick() does
    if (_isFromBefore(known)) {
        return _endsOld(systemId);
    }
    const auto next = [this, systemId, id](const Result &result) { _next(systemId, id, result); };
    const auto vehicle = _engine.vehicle(systemId);
    if (!vehicle) {
        return _endFlow(systemId, {.why = noVehicle()});
    }
    if (const std::string why = whyNotThisKind(systemId); flow.step == Step::Check && !why.empty()) {
        return _endFlow(systemId, {.why = {Reason::OtherKind, why}});
    }
    if (!flow.takesOff) {
        if (flow.px4 && vehicle->customMode == kPx4Takeoff) {
            return _endFlow(systemId, {.why = wouldTakeOff()});
        }
        flow.step = Step::Arm;
        return _orderArm(systemId, next);
    }
    if (vehicle->customMode != (flow.step == Step::Check ? flow.before : flow.ours)) {
        return _endFlow(systemId, {.how = How::Replaced, .why = otherMode()});
    }
    if (known.armed != (flow.step == Step::Arm)) {
        return _endFlow(systemId, {.how = How::Replaced, .why = known.armed == true ? Why(Reason::ArmedByOther, "somebody else has armed the vehicle") : Why(Reason::DisarmedAgain, "the vehicle is disarmed again")});
    }
    const auto takeOff = [&](CommandSender::Order order) {
        order.systemId = systemId;
        order.command = MAV_CMD_NAV_TAKEOFF;
        order.most = 1;
        ++flow.sent;
        _send(std::move(order), next);
    };
    switch (flow.step) {
    case Step::Check:
        flow.step = Step::Prepare;
        if (!flow.px4) {
            return _orderMode(systemId, "guided", next);
        }
        if (!known.seaLevelAt || _now() - *known.seaLevelAt > kOldHeight) {
            return _endFlow(systemId, {.why = {Reason::SeaLevelUnknown, "how high the vehicle stands above the sea is not known"}});
        }
        // NaN: where it is
        return takeOff({.params = {0, 0, 0, NAN, NAN, NAN, known.seaLevel + flow.height}, .isSo = [](const auto &state) { return state.mode == kPx4Takeoff; }});
    case Step::Prepare:
        flow.step = Step::Arm;
        return _orderArm(systemId, next);
    case Step::Arm:
        flow.step = flow.px4 ? Step::Rise : Step::TakeOff;
        flow.until = _now() + kRises;
        if (!flow.px4) {
            takeOff({.params = {0, 0, 0, 0, 0, 0, flow.height}});
        }
        return;
    case Step::TakeOff:
    case Step::Rise:
        return;
    }
}

/// The result of a step
void Commands::_next(uint8_t systemId, int id, const Result &result)
{
    using Step = Known::Flow::Step;
    std::optional<Known::Flow> &flow = _known[systemId].flow;
    if (!flow || flow->id != id) {
        return;
    }
    if (!flow->takesOff) {
        return _endFlow(systemId, result);
    }
    if (flow->step == Step::TakeOff) {
        // Accepted, or nobody knows: whether it leaves the ground is seen
        if (result.how == How::Done || result.how == How::Unknown) {
            flow->step = Step::Rise;
            return;
        }
        Result refused = result;
        refused.leftArmed = true;
        refused.why += std::string(refused.why.empty() ? "" : "; ") + "the vehicle is armed";
        return _endFlow(systemId, std::move(refused));
    }
    if (result.how != How::Done) {
        return _endFlow(systemId, result);
    }
    _step(systemId, id);
}

void Commands::_endFlow(uint8_t systemId, Result result)
{
    Known &known = _known[systemId];
    const Known::Flow flow = std::move(*known.flow);
    known.flow.reset();
    if (flow.takesOff && flow.px4 && flow.sent > 0 && result.how != How::Done) {
        known.back = std::max(_late(systemId), _now() + kLooksAfter);
    }
    if (flow.takesOff && result.why.reason == Reason::OtherMode) {
        result.leftArmed = known.armed == true;
    }
    flow.done(result);
}

/// Nothing more is sent of it
void Commands::_stopFlow(uint8_t systemId, const Why &why)
{
    const auto known = _known.find(systemId);
    if (known == _known.end() || !known->second.flow) {
        return;
    }
    if (known->second.flow->takesOff) {
        for (const uint16_t command : {kDisarm, uint16_t(MAV_CMD_NAV_TAKEOFF), kSetMode}) {
            _sender.stop(systemId, command, why);
        }
    } else if (known->second.flow->step != Known::Flow::Step::Check) {
        return;                             // it is sent: how it ends is said by the sender
    }
    _endFlow(systemId, {.how = How::Replaced, .why = why});
}

void Commands::_tickFlow(uint8_t systemId)
{
    using Step = Known::Flow::Step;
    Known &known = _known[systemId];
    if (known.flow && known.flow->step == Step::Check && _now() >= known.flow->checked) {
        return _endFlow(systemId, {.why = {Reason::CheckSilent, "the check before arming does not answer"}});
    }
    if (known.flow && known.flow->step == Step::Check && _readingBy) {
        Known::Flow &flow = *known.flow;
        const std::optional<Reading> reading = _readingBy(systemId);
        if (reading && !flow.reading) {
            flow.param = _now();
        }
        flow.reading = reading;
        if (reading && _now() - flow.param >= kNoParam) {
            return _endFlow(systemId, {.why = {Reason::NoParameters, "no parameter has come for " + std::to_string(kNoParam.count()) + " s: " + std::to_string(reading->known) +
                                              (reading->count > 0 ? " of " + std::to_string(reading->count) : "") + " are read"}});
        }
    }
    if (known.flow && known.flow->takesOff) {
        const Known::Flow &flow = *known.flow;
        const bool begun = flow.step != Step::Check;
        if (flow.until && known.flies) {
            return _endFlow(systemId, {.how = How::Done, .sent = 1});
        }
        if (known.mode && *known.mode != flow.ours && (flow.reached || *known.mode != flow.before)) {
            return _stopFlow(systemId, otherMode());
        }
        if (begun && flow.step == Step::Rise && known.armed == false) {
            return _endFlow(systemId, {.how = How::NotDone, .why = {Reason::DisarmedOnGround, "the vehicle was disarmed before it left the ground"}, .sent = 1});
        }
        if (flow.step == Step::Rise && _now() >= *flow.until) {
            return _endFlow(systemId, {.how = How::Unknown, .why = {Reason::NotSeenRising, "the vehicle is armed, but does not show that it has left the ground"}, .sent = 1});
        }
        return;
    }
    if (known.goesBack && known.armed == true) {
        known.goesBack = false;
        return _sender.stop(systemId, kSetMode, {Reason::ArmedByOther, "somebody has armed the vehicle"});
    }
    if (!known.back || known.flow || !known.orders.empty()) {
        return;
    }
    if (known.armed == true || known.mode != kPx4Takeoff) {
        if (known.armed == true || _now() >= *known.back) {
            known.back.reset();
        }
        return;
    }
    known.back.reset();
    known.goesBack = true;
    _orderMode(systemId, "hold", [this, systemId](const Result &result) {
        Known &now = _known[systemId];
        now.goesBack = false;
        if (result.how != How::Done && now.mode == kPx4Takeoff && now.armed == false) {
            _happened.push_back({.kind = Event::Kind::StaysInTakeoff, .systemId = systemId});
        }
    });
}

/// Once: a late copy arms what was disarmed meanwhile
void Commands::_orderArm(uint8_t systemId, Done done)
{
    Known &known = _known[systemId];
    known.lateArm[true] = _late(systemId);
    const int id = known.flow->id;
    known.arms = id;
    known.armedMeanwhile = false;
    // Not in `done`: that one comes only after the reasons of a refusal, seconds later
    const auto ended = [this, systemId, id](How how) {
        Known &now = _known[systemId];
        if (now.arms != id) {
            return;                         // a newer one is open
        }
        now.arms.reset();
        // "Done" says only that the vehicle is armed. The user wants it while the order is still his: a takeoff that he has broken off
        // arms it all the same when that was on its way
        if (how == How::Done && now.flow && now.flow->id == id) {
            now.disarmed.reset();
        } else if (now.disarmed && now.armedMeanwhile && now.armed == true) {
            now.disarmed.reset();
            _happened.push_back({.kind = Event::Kind::ArmedAgain, .systemId = systemId});
        }
    };
    _send({.systemId = systemId, .command = kDisarm, .params = {1}, .most = 1, .isSo = [](const auto &state) { return state.armed; }},
          [this, systemId, done = std::move(done)](const Result &result) {
              if (result.sent > 0) {
                  _known[systemId].lateArm[true] = _late(systemId);
              }
              done(result);
          }, ended);
}

void Commands::_height(const mavlink_message_t &message)
{
    Known &known = _known[message.sysid];
    known.seaLevel = float(mavlink_msg_global_position_int_get_alt(&message)) / 1000;
    known.seaLevelAt = _now();
}

/// Also one that has come before: over a bad link the list is asked for again, and the vehicle does answer
void Commands::_param(const mavlink_message_t &message)
{
    const auto known = _known.find(message.sysid);
    if (known != _known.end() && known->second.flow) {
        known->second.flow->param = _now();
    }
}

std::optional<Commands::Reading> Commands::reading(uint8_t systemId) const
{
    const auto known = _known.find(systemId);
    return known != _known.end() && known->second.flow && known->second.flow->step == Known::Flow::Step::Check ? known->second.flow->reading : std::nullopt;
}

void Commands::_orderMode(uint8_t systemId, std::string_view name, Done done)
{
    const auto vehicle = _engine.vehicle(systemId);
    if (!vehicle) {
        return done({.why = noVehicle()});
    }
    if (const std::string why = whyNotThisKind(systemId); !why.empty()) {
        return done({.why = {Reason::OtherKind, why}});
    }
    if (modesOf(vehicle->autopilot, vehicle->type).empty()) {
        return done({.why = {Reason::UnknownModes, "the modes of this vehicle are not known"}});
    }
    const auto mode = modeNamed(vehicle->autopilot, vehicle->type, name);
    const auto params = mode ? modeParams(vehicle->autopilot, vehicle->type, *mode) : std::nullopt;
    if (!params) {
        return done({.why = mode ? Why(Reason::ModeCannotBeSet, "this mode cannot be set") : Why(Reason::NoSuchMode, "this vehicle has no such mode")});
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
void Commands::_send(CommandSender::Order order, Done done, std::function<void(How)> ended)
{
    const uint8_t systemId = order.systemId;
    const bool disarms = order.command == kDisarm;
    const std::optional<int> watch = _reasons ? std::optional(_reasons->watch(systemId)) : std::nullopt;
    if (watch) {
        _watches.insert(*watch);
    }
    _sender.send(std::move(order), [this, systemId, disarms, watch, done = std::move(done), ended = std::move(ended)](const CommandSender::Result &sent) {
        if (ended) {
            ended(sent.how);
        }
        Result result{.how = sent.how, .result = sent.result, .why = sent.why, .sent = sent.sent};
        const auto tell = [this, systemId, disarms, done](Result refused) {
            if (disarms && refused.how == How::Refused && refused.reasons.empty() && _known[systemId].flies) {
                refused.why = {Reason::InTheAir, "the vehicle is in the air"};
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

    const auto ours = [now](const auto &late, auto to) { const auto one = late.find(to); return one != late.end() && now < one->second; };
    if (known.armed && *known.armed != armed) {
        _happened.push_back({.kind = Event::Kind::ArmedChanged, .systemId = message.sysid, .armed = armed, .byUs = ours(known.lateArm, armed)});
    }
    known.armed = armed;
    if (values.autopilot == MAV_AUTOPILOT_ARDUPILOTMEGA && isMulticopter(values.type) && (values.system_status == MAV_STATE_ACTIVE || values.system_status == MAV_STATE_STANDBY)) {
        known.flies = values.system_status == MAV_STATE_ACTIVE;         // it says so all the time, and by EXTENDED_SYS_STATE only when asked
    }
    if (known.mode && *known.mode != mode) {
        const bool byUs = known.ordered() == mode || known.late.contains(mode) || (known.flow && known.flow->sent > 0 && mode == known.flow->ours);
        _happened.push_back({.kind = Event::Kind::ModeChanged, .systemId = message.sysid, .from = *known.mode, .to = mode, .armed = armed, .byUs = byUs});
    }
    if (known.flow && mode == known.flow->ours) {
        known.flow->reached = true;
    }

    // A mode that nobody here has ordered: the last wish is not ours. Whether the pilot or the vehicle itself has chosen it,
    // the HEARTBEAT does not say
    if (const auto ordered = known.ordered(); ordered && known.mode && mode != *known.mode && mode != *ordered && !known.late.contains(mode)) {
        _sender.stop(message.sysid, kSetMode, {Reason::OtherMode, "the mode was changed on the vehicle meanwhile"});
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
    if (known.arms) {
        known.armedMeanwhile |= armed && known.disarmed && now < *known.disarmed;
    } else if (known.disarmed && armed) {
        if (now < *known.disarmed) {
            _happened.push_back({.kind = Event::Kind::ArmedAgain, .systemId = message.sysid});
        }
        known.disarmed.reset();
    }
}

std::string Commands::whyNotThisKind(uint8_t systemId) const
{
    const auto known = _known.find(systemId);
    return known == _known.end() || known->second.names.wrong.empty() ? std::string()
                                                                     : "this is not the kind of vehicle that it says: " + known->second.names.wrong;
}

/// One of its modes after the other, until the table knows one too. ArduCopter 4.7.3 sends only the first when it is asked for all
void Commands::_askModes(uint8_t systemId)
{
    const auto vehicle = _engine.vehicle(systemId);
    Known::Names &names = _known[systemId].names;
    if (!vehicle || vehicle->lost) {
        names.index = 1;                // another one may come back
        names.request = {};
        names.settled = false;
        return;
    }
    if (vehicle->autopilot != MAV_AUTOPILOT_ARDUPILOTMEGA || modesOf(vehicle->autopilot, vehicle->type).empty() || names.settled) {
        return;
    }
    // One that was wrong gets no mode until it is known better, also not to come home: so it is asked on, as Identity does
    const bool over = names.request.over(kMostModeQuestions);
    if ((over && names.wrong.empty()) || names.request.waits(_now(), over ? Identity::seldom : kAgainModes)) {
        return;
    }
    mavlink_command_long_t values{};
    values.target_system = systemId;
    values.target_component = MAV_COMP_ID_AUTOPILOT1;
    values.command = MAV_CMD_REQUEST_MESSAGE;
    values.param1 = float(MAVLINK_MSG_ID_AVAILABLE_MODES);
    values.param2 = float(names.index);
    mavlink_message_t message{};
    (void) mavlink_msg_command_long_encode(0, 0, &message, &values);
    (void) names.request.send(_engine, _now(), message);
}

/// Also one that somebody else has asked for
void Commands::_modeName(const mavlink_message_t &message)
{
    const auto vehicle = _engine.vehicle(message.sysid);
    if (!vehicle || vehicle->autopilot != MAV_AUTOPILOT_ARDUPILOTMEGA) {
        return;
    }
    mavlink_available_modes_t values;
    mavlink_msg_available_modes_decode(&message, &values);
    const auto end = std::find(std::begin(values.mode_name), std::end(values.mode_name), '\0');
    const SaidMode said{values.custom_mode, std::string(std::begin(values.mode_name), size_t(end - std::begin(values.mode_name)))};
    Known::Names &names = _known[message.sysid].names;
    const std::vector<Mode> &table = modesOf(vehicle->autopilot, vehicle->type);
    if (std::none_of(table.begin(), table.end(), [&](const Mode &mode) { return mode.customMode == said.customMode; })) {
        if (!names.settled && values.mode_index == names.index) {
            names.settled = values.mode_index >= values.number_modes;       // that was the last one
            ++names.index;
            names.request = {};
        }
        return;
    }
    names.settled = true;
    names.wrong = modesDisagree(vehicle->autopilot, vehicle->type, {said}).value_or("");
    if (!names.wrong.empty()) {
        _sender.stop(message.sysid, kSetMode, {Reason::OtherKind, "this is not the kind of vehicle that it says"});      // its numbers mean something else there
    }
}

void Commands::tick()
{
    const std::shared_ptr<bool> alive = _alive;
    std::vector<uint8_t> old;
    for (const auto &[systemId, known] : _known) {
        if (_isFromBefore(known)) {
            old.push_back(systemId);
        }
    }
    for (const uint8_t systemId : old) {
        _endsOld(systemId);                 // who is told may order something, or end us
        if (!*alive) {
            return;
        }
    }
    _ticked = _now();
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
    std::vector<uint8_t> all;
    for (const auto &[systemId, known] : _known) {
        all.push_back(systemId);
    }
    for (const uint8_t systemId : all) {
        _askModes(systemId);
        _tickFlow(systemId);
        if (!*alive) {
            return;
        }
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
