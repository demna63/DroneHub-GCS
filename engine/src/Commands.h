#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "CommandSender.h"
#include "Reasons.h"
#include "Modes.h"

namespace dh {

/// Why a vehicle has refused, in its own words. Commands only asks; who listens to the texts is somebody else
class RefusalReasons
{
public:
    using Found = std::function<void(std::vector<std::string>)>;

    virtual ~RefusalReasons() = default;
    /// Just before a command is sent: from now on the texts of this vehicle count. Ends with refused() or drop()
    virtual int watch(uint8_t systemId) = 0;
    /// `found` is called once, later, and never after drop()
    virtual void refused(int watch, Found found) = 0;
    virtual void drop(int watch) = 0;
};

/// What the user orders a vehicle to do (docs/B10_VEHICLE_PLAN_ka.md): to disarm and to change the mode. Never by force.
///
/// To return, to land and to hold are sent up to 5 times, another mode 3 times. But only the last wish counts: a newer command,
/// or a mode that somebody else has chosen meanwhile (the pilot with the transmitter), and the older one is not sent any more.
///
/// Has a CommandSender of its own, so there may be only one of these for an engine. tick() some times a second, after the ones
/// of the engine and of the round trip.
class Commands
{
public:
    using Time = Engine::Time;
    using How = CommandSender::How;
    using Reason = CommandSender::Reason;
    using Why = CommandSender::Why;

    struct Result
    {
        How how = How::NotSent;
        std::optional<uint8_t> result{};        ///< MAV_RESULT of the last answer that counts
        std::vector<std::string> reasons{};     ///< of the vehicle, as it wrote them
        Why why{};                              ///< in our words
        int sent = 0;
        std::vector<std::string> toConfirm{};   ///< to arm: what the user has to agree to first, all of it. See BeforeArm
        bool leftArmed = false;                 ///< the takeoff has failed, or another mode has ended it, and the vehicle is armed. Also when it has said why
    };
    using Done = std::function<void(const Result &)>;

    /// A late copy, or somebody else. Said once, and nothing is sent: the user decides
    struct Event
    {
        enum class Kind {
            ArmedChanged,       ///< `armed`, `byUs`
            ModeChanged,        ///< `from`, `to`, `byUs`
            ArmedAgain,         ///< it was disarmed by us just now
            ModeReverted,       ///< it had changed to `from` for us just now, and is in the mode before that, or in one that we ordered earlier
            StaysInTakeoff,     ///< PX4: a takeoff has broken off, and it could not be brought back to Hold. It takes off with the
                                ///< next arming, whoever arms
        };
        Kind kind;
        uint8_t systemId = 0;
        uint32_t from = 0, to = 0;      ///< custom_mode
        bool armed = false, byUs = false;
    };

    Commands(Engine &engine, RoundTrip &roundTrip, std::function<Time()> now = Engine::Clock::now);
    ~Commands();
    Commands(const Commands &) = delete;
    Commands &operator=(const Commands &) = delete;

    /// Before the first command. Without it a refusal has no reasons. It must live longer than this
    void explainBy(RefusalReasons *reasons) { _reasons = reasons; }
    /// The same with the texts of the vehicle itself, and with its checks when it has not said why
    void explain();

    /// `done` is called once, perhaps before these return, and may order the next thing or end this
    void disarm(uint8_t systemId, Done done);
    void setMode(uint8_t systemId, std::string_view name, Done done);       ///< Mode::name
    void rtl(uint8_t systemId, Done done) { setMode(systemId, "rtl", std::move(done)); }
    void land(uint8_t systemId, Done done) { setMode(systemId, "land", std::move(done)); }
    /// Somebody else in the program sends this vehicle something newer that does not come through here: to fly to a place, to start the
    /// mission, the emergency stop. No older mode is repeated after it, and what is only being checked is not armed. To disarm goes on
    void newer(uint8_t systemId, const std::string &why);

    /// What a check says. `toConfirm`: what has changed and nobody has seen, such as "RTL_ALT: 30 -> 10"
    class Answer
    {
    public:
        using Say = std::function<void(bool ok, const std::string &why, const std::vector<std::string> &toConfirm)>;
        explicit Answer(Say say) : _say(std::move(say)) {}
        void operator()(bool ok, const std::string &why, const std::vector<std::string> &toConfirm = {}) const { _say(ok, why, toConfirm); }

    private:
        Say _say;
    };
    /// Whether it may be armed: the plan and the parameters in it are the ones that the user knows. `answer` once, perhaps at once
    using BeforeArm = std::function<void(uint8_t systemId, Answer answer)>;
    /// Without it nothing is armed
    void checkBy(BeforeArm check) { _beforeArm = std::move(check); }
    /// Of the parameters that are being read
    struct Reading
    {
        size_t known = 0;
        uint16_t count = 0;         ///< how many the vehicle says it has. 0: not known yet
    };
    /// Whether the check reads parameters now, asked in each tick() while it runs. When it does and none has come for 10 s, the vehicle
    /// is not armed. While they come, and while something else is read, the check may take its 60 s
    void readingBy(std::function<std::optional<Reading>(uint8_t systemId)> reading) { _readingBy = std::move(reading); }
    /// To be shown: how far the check of an arm() or a takeoff() is. Empty: none runs, or it does not read parameters
    std::optional<Reading> reading(uint8_t systemId) const;
    /// Sent once, and only when checkBy() allows it and all that has to be confirmed is in `agreed`. It is remembered until then: the
    /// check says it only once, for what it has read is what is known from then on
    void arm(uint8_t systemId, Done done, std::vector<std::string> agreed = {});
    /// Of a multicopter that is disarmed: arms it, and takes off to so many metres above where it stands. Done when it has left
    /// the ground. Each step only while the vehicle is in the mode of the step before: when somebody chooses another mode, or
    /// the user orders something else, no further step follows. A PX4 that is left disarmed in the mode Takeoff is brought back to Hold
    void takeoff(uint8_t systemId, float height, Done done, std::vector<std::string> agreed = {});

    /// That can be set. Empty also when nobody knows the modes of such a vehicle, and when an ArduPilot calls one of its modes
    /// otherwise than the table does: a QuadPlane may call itself a quadrotor, and its number 6 is not RTL (#292). It is asked
    /// when it is first heard and when it was lost: one of its modes, until there is one that the table knows too. A firmware
    /// that does not answer is taken for what its HEARTBEAT says: on a bad link nobody may be kept from bringing it home
    std::vector<Mode> modes(uint8_t systemId) const;
    /// That an ArduPilot calls one of its modes otherwise, and which. Empty: nothing is known against it
    std::string whyNotThisKind(uint8_t systemId) const;

    void onEvent(std::function<void(const Event &)> handler) { _onEvent = std::move(handler); }
    void tick();

private:
    struct Known;

    class Texts;

    /// ended: at once when the sender knows it, before the reasons of a refusal are there
    void _send(CommandSender::Order order, Done done, std::function<void(How)> ended = {});
    void _check(uint8_t systemId, Reasons::Ended ended);
    void _orderMode(uint8_t systemId, std::string_view name, Done done);
    void _orderArm(uint8_t systemId, Done done);
    void _begin(uint8_t systemId, bool takesOff, float height, Done done, std::vector<std::string> agreed);
    void _step(uint8_t systemId, int flow);
    void _next(uint8_t systemId, int flow, const Result &result);
    void _endFlow(uint8_t systemId, Result result);
    void _stopFlow(uint8_t systemId, const Why &why);
    bool _isFromBefore(const Known &known) const;           ///< a standstill of the program
    void _endsOld(uint8_t systemId);
    void _tickFlow(uint8_t systemId);
    void _height(const mavlink_message_t &message);
    void _param(const mavlink_message_t &message);
    void _modeName(const mavlink_message_t &message);
    void _askModes(uint8_t systemId);
    Time _late(uint8_t systemId) const;
    void _heartbeat(const mavlink_message_t &message);
    void _landed(const mavlink_message_t &message);

    Engine &_engine;
    RoundTrip &_roundTrip;
    const std::function<Time()> _now;
    CommandSender _sender;
    RefusalReasons *_reasons = nullptr;
    BeforeArm _beforeArm;
    std::function<std::optional<Reading>(uint8_t)> _readingBy;
    std::function<void(const Event &)> _onEvent;
    std::vector<int> _listeners;
    std::map<uint8_t, Known> _known;
    std::set<int> _watches;             ///< of `_reasons`
    std::unique_ptr<Texts> _texts;      ///< of explain()
    std::map<uint8_t, std::vector<Reasons::Ended>> _checks;     ///< who waits for the checks that run
    std::shared_ptr<bool> _alive = std::make_shared<bool>(true);        ///< who is told something may end this
    int _flows = 0;
    int _orders = 0;                    ///< of modes
    std::vector<Event> _happened;       ///< nobody knows it yet
    std::optional<Time> _ticked;
};

} // namespace dh
