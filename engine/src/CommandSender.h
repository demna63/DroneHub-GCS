#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <list>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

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
        bool newest = false;            ///< an open one with the same number ends now (Replaced). Otherwise this one is not sent.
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
    struct Result
    {
        How how = How::NotSent;
        std::optional<uint8_t> result{};        ///< MAV_RESULT of the last answer that counts
        std::string why{};                      ///< in our words
        int sent = 0;                           ///< how often. What the link has not taken does not count
    };
    using Done = std::function<void(const Result &)>;

    CommandSender(Engine &engine, RoundTrip &roundTrip, std::function<Time()> now = Engine::Clock::now);
    CommandSender(Engine &engine, RoundTrip &roundTrip, Config config, std::function<Time()> now);
    ~CommandSender();
    CommandSender(const CommandSender &) = delete;
    CommandSender &operator=(const CommandSender &) = delete;

    /// Now, if it can be. `done` is called once, perhaps before this returns, and may send the next one. Only when the sender
    /// itself ends before it is not called
    void send(Order order, Done done);
    bool open(uint8_t systemId, uint16_t command) const;

    void tick();

    /// A second one of these can arm a vehicle, or let it take off, against the last wish of the user
    static bool onlyOnce(const Order &order);

private:
    struct Open;
    struct Known;

    void _heartbeat(const mavlink_message_t &message);
    void _ack(const mavlink_message_t &message);
    void _any(const mavlink_message_t &message);
    void _begin(Known &known, Open one);
    void _transmit(Known &known, Open &one);
    void _askState(Open &one);
    std::optional<Result> _judge(Known &known, Open &one);      ///< Empty: it goes on
    void _end(Known &known, Open &one, Result result);
    void _tell();
    Duration _arrivesWithin(uint8_t systemId) const;            ///< a command, and what the vehicle says after it

    Engine &_engine;
    RoundTrip &_roundTrip;
    const Config _config;
    const std::function<Time()> _now;
    std::vector<int> _listeners;
    std::map<uint8_t, Known> _known;
    std::deque<std::pair<Done, Result>> _ended;         ///< nobody knows it yet
    bool _telling = false;
    int _orders = 0;
};

} // namespace dh
