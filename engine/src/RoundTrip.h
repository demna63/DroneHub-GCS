#pragma once

#include <deque>
#include <functional>
#include <map>
#include <optional>

#include "Engine.h"

namespace dh {

/// How long a message and its answer take, and so how long to wait for an answer before asking again. Shared by all that ask a
/// vehicle. Measured with TIMESYNC: the vehicle sends the number of the question back, so copies and disorder change nothing.
/// tick() some times a second, after the one of the engine
class RoundTrip
{
public:
    using Time = Engine::Time;
    using Duration = std::chrono::milliseconds;

    struct Config
    {
        Duration least{1500};               ///< to wait. Also the first time while nothing is known; then twice as long every time
        Duration most{6000};
        Duration every{2000};               ///< a question, while something is going on
        int atOnce = 3;                     ///< questions at the beginning
        size_t of = 5;                      ///< the greatest of the last answers counts
        Duration forgotten{10000};          ///< a later answer does not count
    };

    explicit RoundTrip(Engine &engine, std::function<Time()> now = Engine::Clock::now);
    RoundTrip(Engine &engine, Config config, std::function<Time()> now);
    ~RoundTrip();
    RoundTrip(const RoundTrip &) = delete;
    RoundTrip &operator=(const RoundTrip &) = delete;

    /// Something is asked of this vehicle now, until end(). They may be nested
    void begin(uint8_t systemId);
    void end(uint8_t systemId);

    /// Empty: no answer yet, or the vehicle was lost or has another address since
    std::optional<Duration> measured(uint8_t systemId) const;
    /// How long to wait for the answer. `before`: how often the same has been asked before in vain
    Duration wait(uint8_t systemId, int before = 0) const;
    /// So slow that even the longest wait may be too short
    bool slow(uint8_t systemId) const;

    void tick();

private:
    struct Known
    {
        int users = 0;
        int toAsk = 0;                      ///< of the ones at the beginning
        Time asked;
        Engine::LinkId link = 0;
        std::map<int64_t, Time> questions;
        std::deque<Duration> answers;
    };

    void _received(const mavlink_message_t &message);

    Engine &_engine;
    const Config _config;
    const std::function<Time()> _now;
    int _listener = 0;
    int64_t _last = 0;                      ///< number of a question: never the same twice
    std::map<uint8_t, Known> _known;
};

} // namespace dh
