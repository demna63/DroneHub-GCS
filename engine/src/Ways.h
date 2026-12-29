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

/// The links on which one id is heard: is it one vehicle, or are there two? Each way is asked for the number of the hardware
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

    /// What to ask now, once a second. `open`: the ways on which the vehicle is heard. With only one way: nothing
    std::vector<Question> ask(Time now, const std::vector<Id> &open);
    void saysNumber(Id way, const std::string &uid);
    /// False: it is no answer to one of these questions on this way
    bool saysTime(Id way, int64_t ts1, int64_t tc1, Time now);

    /// They have not the same number, or not the same clock. Once that is seen it stays, also when one of them is silent: until
    /// its way is removed and the ones that are left are seen to be one vehicle, or both have the same number and a clock that
    /// is seen to be the same
    bool two() const { return _two; }

private:
    using Nanoseconds = std::chrono::nanoseconds;

    /// How far the clock of the vehicle is ahead of ours. It was read between our question and the answer
    struct Clock { int round; Nanoseconds least, most; };
    struct Asked { int64_t ts1; int round; Time sent; };
    struct Way
    {
        std::string uid;                        ///< empty: not said, or it has none
        int tries = 0;                          ///< to get it
        int wait = 0;                           ///< seconds until the next one
        std::deque<Asked> asked;
        std::optional<Clock> clock;
    };

    /// What two ways have shown about each other
    struct Pair
    {
        bool two = false;
        Nanoseconds apart{};                    ///< the clocks, at least, when that has shown that there are two
    };

    void _judge();

    std::map<Id, Way> _ways;
    std::map<std::pair<Id, Id>, Pair> _pairs;   ///< the lower id first
    bool _two = false;
    int _round = 0;
    int64_t _last = 0;                          ///< ts1: never the same twice
};

} // namespace dh
