#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "Engine.h"
#include "RoundTrip.h"

namespace dh {

/// Sends one COMMAND_LONG to a vehicle, waits for its answer and sends it again when it may (docs/B10_VEHICLE_PLAN_ka.md). It does
/// not know what a mode or a takeoff is: who asks says how the vehicle looks when it has done it. Like the engine it knows no
/// clock and no thread: tick() some times a second, after the ones of the engine and of the round trip.
///
/// COMMAND_ACK names only the number of the command: not which sending it answers, nor whether to arm or to disarm. While
/// an earlier command with the same number has no answer, the next one is taken for its answer. And "done" is
/// said when a HEARTBEAT shows it that has left the vehicle after the command came, and never because of an ACCEPTED alone.
///
/// To arm, to take off and to start the mission are sent once, whatever the order says: a copy that comes late arms a vehicle
/// that was disarmed since. The user may ask again, but not while the one before may still be on its way.
class CommandSender
{
public:
    using Time = Engine::Time;
    using Duration = std::chrono::milliseconds;

    struct Config
    {
        size_t mostOpen = 4;            ///< with one vehicle. More only for what is urgent. PX4 has room for 8, also for the ones of others,
                                        ///< and loses the rest without a word
        Duration askState{400};         ///< a HEARTBEAT, while a command is open: by itself it comes once a second
        Duration progress{5000};        ///< at least so long after an IN_PROGRESS, each time from the beginning
        Duration old{3000};             ///< a HEARTBEAT: how the vehicle is now is not known any more
        Duration refusedAgain{200};     ///< the link has not taken it
        Duration standstill{3000};      ///< so long without tick(): nothing that was ordered before is sent any more
    };

    /// Of the last HEARTBEAT
    struct State
    {
        bool armed = false;
        uint32_t mode = 0;              ///< custom_mode
    };

    struct Order
    {
        uint8_t systemId = 0;
        uint16_t command = 0;           ///< MAV_CMD
        std::array<float, 7> params{};
        int most = 1;                   ///< how often it is sent in all. No more than once where a copy is dangerous: see onlyOnce()
        std::function<bool(const State &)> isSo{};      ///< the vehicle has done it. Without it the last COMMAND_ACK decides, and
                                                        ///< for REQUEST_MESSAGE the message itself
        std::function<bool(const mavlink_message_t &)> isAnswer{};      ///< for REQUEST_MESSAGE with a param2, as an index: whether
                                                        ///< the message is that one. Without it such a question is not sent
        bool newest = false;            ///< an open one with the same number ends now (Replaced). Otherwise this one is not sent,
                                        ///< also to disarm while an arm is open: who disarms must set it.
                                        ///< Never for what is sent only once
        bool urgent = false;            ///< also when `mostOpen` are open. To disarm always is
        bool evenIfSilent = false;      ///< also without a HEARTBEAT lately: there is no better way than to try.
                                        ///< Never for what is sent only once
    };

    enum class How {
        Done,           ///< the vehicle shows it
        Refused,        ///< it has said so, and shows that it has not done it
        NotDone,        ///< it was asked as often as it may be, and shows that it has not done it. With `result` ACCEPTED: although it has said that it would
        Unknown,        ///< it may have done it, or may still do it
        Replaced,       ///< by a newer one, which may have overtaken it: it may have been done, too
        NotSent,        ///< `why`
    };
    /// Why it was not done, for a program that says it in its own words. Also those of dh::Commands
    enum class Reason {
        None,
        NoVehicle,              ///< never heard
        NotHeardLately,         ///< so nobody knows how it is now
        Lost,
        LinkRefuses,
        // Beside other commands
        StillOpen,              ///< the one before has no answer yet
        MayStillArrive,         ///< the one before, and it is sent only once
        TooMany,
        NotAllowed,             ///< this is never sent: a mistake of the program
        Newer,                  ///< something newer counts
        StoodStill,             ///< the program, for some seconds: whoever gave the order has long done something else
        // What the vehicle does
        NoAnswer,
        NoAnswerMayArrive,      ///< sent once: it may still do it
        AnswerToOlder,          ///< perhaps: it may still do it
        NotDone,                ///< accepted, and not done
        NotShown,               ///< it does not say how it is
        RefusedNotShown,        ///< refused, and it does not say how it is
        SaysNothingMore,        ///< it has begun
        InTheAir,               ///< so it is not disarmed
        // Its mode, and who else gives orders
        OtherKind,              ///< its modes are those of another kind of vehicle
        UnknownModes,
        NoSuchMode,
        ModeCannotBeSet,
        OtherMode,              ///< somebody has chosen another one meanwhile
        ArmedByOther,
        DisarmedAgain,
        // To arm and to take off
        InModeTakeoff,          ///< PX4: armed, it would take off
        BeingArmed,
        NobodyChecks,
        CheckFailed,            ///< the text is the one of the check
        CheckSilent,
        NoParameters,           ///< they are being read, and none comes any more
        ToConfirm,              ///< Commands::Result::toConfirm
        OnlyMulticopter,
        WrongHeight,
        ArmedAlready,
        ArmedUnknown,
        SeaLevelUnknown,
        DisarmedOnGround,       ///< before it has left the ground
        NotSeenRising,          ///< it is armed
    };
    /// The text, in English, with its Reason. There is none without the other
    struct Why : std::string
    {
        Reason reason = Reason::None;
        Why() = default;
        Why(Reason why, std::string text) : std::string(std::move(text)), reason(why) {}
    };
    struct Result
    {
        How how = How::NotSent;
        std::optional<uint8_t> result{};        ///< MAV_RESULT of the last answer that counts
        Why why{};                              ///< in our words
        int sent = 0;                           ///< how often. What the link has not taken does not count
    };
    using Done = std::function<void(const Result &)>;

    CommandSender(Engine &engine, RoundTrip &roundTrip, std::function<Time()> now = Engine::Clock::now);
    CommandSender(Engine &engine, RoundTrip &roundTrip, Config config, std::function<Time()> now);
    ~CommandSender();
    CommandSender(const CommandSender &) = delete;
    CommandSender &operator=(const CommandSender &) = delete;

    /// Now, if it can be. `done` is called once, perhaps before this returns, and may send the next one. Only when the sender
    /// itself ends before it is not called. While another one is being sent (the link may close at that, and who hears of it may
    /// call this) it begins right after that
    void send(Order order, Done done);
    bool open(uint8_t systemId, uint16_t command) const;
    /// An open one is not sent any more: something newer counts. What is on its way may still be done, so its result comes when
    /// that is clear: Replaced with `why`, unless the vehicle shows or says something else
    void stop(uint8_t systemId, uint16_t command, const Why &why);

    void tick();

    /// A second one of these can arm a vehicle, or let it take off, against the last wish of the user
    static bool onlyOnce(const Order &order);

private:
    struct Open;
    struct Known;
    struct Work;

    const std::shared_ptr<Work> _work;      ///< who is called from inside may end this object, and what is running goes on to its end
};

} // namespace dh
