#include "Ways.h"

#include <algorithm>

namespace dh {

namespace {
constexpr std::chrono::milliseconds kSameClock{50};     ///< The clocks of one vehicle on two ways agreed within 21 ms (docs/B11_DUAL_LINK_PLAN_ka.md)
constexpr std::chrono::milliseconds kDeafAfter{3500};   ///< without an answer; like the heartbeat, Engine::Config::lostAfter
constexpr std::chrono::seconds kTooLate{10};            ///< an answer
constexpr int kMostWait = 10;                           ///< seconds until the number is asked for again: 1, 2, 4, then this
constexpr int64_t kOurs = int64_t(1) << 62;             ///< Others who ask with TIMESYNC (RoundTrip) count from the time, far below
constexpr int64_t kNoClock = int64_t(1) << 61;          ///< ns: 73 years since the start
} // namespace

void Ways::remove(Id way)
{
    _ways.erase(way);
    _judge();
}

void Ways::forget(Id way)
{
    if (const auto found = _ways.find(way); found != _ways.end()) {
        found->second = {};
    }
}

std::vector<Ways::Question> Ways::ask(Time now, const std::vector<Id> &open)
{
    std::vector<Question> questions;
    for (auto &[id, way] : _ways) {
        if (open.size() < 2 || std::find(open.begin(), open.end(), id) == open.end()) {
            way.asking.reset();
        }
    }
    if (_ways.size() < 2) {
        return questions;
    }
    ++_round;
    for (const Id id : open) {
        const auto found = _ways.find(id);
        if (found == _ways.end()) {
            continue;
        }
        Way &way = found->second;
        Question question{id, false, {}};
        // While there seem to be two it may change without a silence: a radio is put on the other one
        if ((way.uid.empty() || _two) && --way.wait <= 0) {
            question.number = true;
            way.wait = way.tries < 3 ? 1 << way.tries : kMostWait;
            ++way.tries;
        }
        std::erase_if(way.asked, [&](const Asked &one) { return now - one.sent > kTooLate; });
        if (open.size() > 1) {                  // one clock alone says nothing
            _last = std::max(_last + 1, kOurs + int64_t(Nanoseconds(now.time_since_epoch()).count()));
            way.asked.push_back({_last, _round, now});
            question.clock = _last;
            way.asking = way.asking.value_or(now);
        }
        if (question.number || question.clock) {
            questions.push_back(question);
        }
    }
    return questions;
}

void Ways::saysNumber(Id way, const std::string &uid)
{
    if (const auto found = _ways.find(way); found != _ways.end() && !uid.empty()) {
        found->second.uid = uid;
        _judge();
    }
}

bool Ways::saysTime(Id way, int64_t ts1, int64_t tc1, Time now)
{
    const auto found = _ways.find(way);
    if (found == _ways.end()) {
        return false;
    }
    auto &asked = found->second.asked;
    const auto question = std::find_if(asked.begin(), asked.end(), [&](const Asked &one) { return one.ts1 == ts1; });
    if (question == asked.end()) {
        return false;
    }
    const Asked was = *question;
    asked.erase(question);
    if (tc1 != 0 && now - was.sent < kDeafAfter) {
        found->second.answered = now;
        _answers = true;
    }
    auto &clock = found->second.clock;
    if (now - was.sent <= kTooLate && tc1 > 0 && tc1 < kNoClock && (!clock || clock->round < was.round)) {
        const Nanoseconds said{tc1};
        clock = Clock{was.round, said - now.time_since_epoch(), said - was.sent.time_since_epoch()};
        _judge();
    }
    return true;
}

bool Ways::works(Id way, Time now) const
{
    const auto found = _ways.find(way);
    return !_answers || (found != _ways.end() && found->second.answered && now - *found->second.answered < kDeafAfter);
}

bool Ways::deaf(Id way, Time now) const
{
    const auto found = _ways.find(way);
    return found != _ways.end() && found->second.asking && now - *found->second.asking >= kDeafAfter && !works(way, now);
}

bool Ways::sameVehicle(Id one, Id other) const
{
    const auto a = _ways.find(one), b = _ways.find(other);
    return !_two && a != _ways.end() && b != _ways.end() && !a->second.uid.empty() && a->second.uid == b->second.uid;
}

void Ways::_judge()
{
    bool same = true;                           // seen to be, not only not known
    for (auto one = _ways.begin(); one != _ways.end(); ++one) {
        for (auto other = std::next(one); other != _ways.end(); ++other) {
            const Way &a = one->second, &b = other->second;
            if (a.uid.empty() || b.uid.empty()) {
                same = false;
            } else if (a.uid != b.uid) {
                _two = true;
                same = false;
            }
            // Only what was asked at the same time: a vehicle that starts again has another clock afterwards
            if (!a.clock || !b.clock || a.clock->round != b.clock->round) {
                same = same && _apart == Nanoseconds::zero();
                continue;
            }
            const Nanoseconds apart = std::max(a.clock->least - b.clock->most, b.clock->least - a.clock->most);
            if (apart > kSameClock) {
                _two = true;
                _apart = std::max(_apart, apart);
                same = false;
            } else if (_apart != Nanoseconds::zero()) {
                // Slow answers say little: would these have shown the difference that was there?
                const Nanoseconds unsure = a.clock->most - a.clock->least + b.clock->most - b.clock->least;
                same = same && _apart - unsure > kSameClock;
            }
        }
    }
    if (same) {                                 // also when only one is left
        _two = false;
        _apart = {};
    }
}

} // namespace dh
