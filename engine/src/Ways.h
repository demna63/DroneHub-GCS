#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace dh {

/// The links on which one id is heard: is it one vehicle, or are there two, and does it hear us there? Each way is asked for the number of the hardware
/// (AUTOPILOT_VERSION) and for the clock (TIMESYNC). Knows no link and no clock of its own: what is to be asked goes out, and
/// the answers and the time come in
class Ways
{
public:
    using Time = std::chrono::steady_clock::time_point;
    using Id = int;                             ///< of the link

    struct Question
    {
        Id way;
        bool number;                            ///< also for the number of the hardware
        std::optional<int64_t> clock;           ///< ts1 of the TIMESYNC to be sent
    };

    void add(Id way) { (void) _ways.try_emplace(way); }
    void remove(Id way);
    /// Somebody else may be there now: it is heard again after a silence or after the link was closed, or at another address.
    /// Not before: who was there still counts for who is on the others. That there are two stays until the contrary is shown
    void forget(Id way);

    /// What to ask now, once a second. `open`: the ways on which the vehicle is heard. With only one way: nothing.
    /// But a way that is `deaf` is asked for the clock also when it is the only one: else nobody would see that it is over
    std::vector<Question> ask(Time now, const std::vector<Id> &open, std::optional<Id> deaf = {});
    /// Between two rounds, as often as wanted: a way whose answers are missing for a while is asked more often, so that a few
    /// that are lost by chance do not make it look deaf. Only for the clock, and not to compare it
    std::vector<Question> askAgain(Time now, const std::vector<Id> &open);
    void saysNumber(Id way, const std::string &uid);
    /// False: it is no answer to one of these questions on this way
    bool saysTime(Id way, int64_t ts1, int64_t tc1, Time now);

    /// They have not the same number, or not the same clock. Once that is seen it stays, also when one of them is silent: until
    /// its way is removed and the ones that are left are seen to be one vehicle, or both have the same number and a clock that
    /// is seen to be the same
    bool two() const { return _two; }

    /// Whether the vehicle has answered lately on this way: it hears us there, and we hear it. True for one that has never
    /// answered a TIMESYNC on any: nothing is known
    bool works(Id way, Time now) const;
    /// It answers no more there, though it has been asked long enough. False is no answer: perhaps nobody is asked. That it is
    /// over is said by works()
    bool deaf(Id way, Time now) const;
    /// The number that was said there. Empty: not since somebody else may be there, or the vehicle has none
    std::string number(Id way) const;
    /// Whether anybody has answered a TIMESYNC there since then
    bool answered(Id way) const;

private:
    using Nanoseconds = std::chrono::nanoseconds;

    /// How far the clock of the vehicle is ahead of ours. It was read between our question and the answer
    struct Clock { int round; Nanoseconds least, most; };
    struct Asked { int64_t ts1; int round; Time sent; };    ///< round 0: between two of them
    struct Way
    {
        std::string uid;                        ///< empty: not said, or it has none
        bool had = false;                       ///< it was said before somebody else could have come
        int tries = 0;                          ///< to get it
        int wait = 0;                           ///< seconds until the next one
        std::deque<Asked> asked;
        std::optional<Clock> clock;
        std::optional<Time> asking;             ///< since when, once a second. Empty: not now
        std::optional<Time> answered;           ///< the last time, and not too late
    };

    /// What two ways have shown about each other
    struct Pair
    {
        bool two = false;
        Nanoseconds apart{};                    ///< the clocks, at least, when that has shown that there are two
    };

    int64_t _ask(Way &way, int round, Time now);            ///< The ts1
    void _judge();

    std::map<Id, Way> _ways;
    std::map<std::pair<Id, Id>, Pair> _pairs;   ///< the lower id first
    bool _two = false;
    bool _answers = false;                      ///< the vehicle knows TIMESYNC
    std::optional<Time> _lastRound;
    int _round = 0;
    int64_t _last = 0;                          ///< ts1: never the same twice
};

} // namespace dh
