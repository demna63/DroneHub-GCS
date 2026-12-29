#include "Ways.h"

#include <algorithm>

namespace dh {

namespace {
constexpr std::chrono::milliseconds kSameClock{50};     ///< The clocks of one vehicle on two ways agreed within 21 ms (docs/B11_DUAL_LINK_PLAN_ka.md)
constexpr std::chrono::milliseconds kDeafAfter{3500};   ///< without an answer; like the heartbeat, Engine::Config::lostAfter
constexpr std::chrono::seconds kTooLate{10};            ///< an answer
constexpr std::chrono::seconds kPause{2};               ///< between two rounds, which are a second apart
constexpr int kMostWait = 10;                           ///< seconds until the number is asked for again: 1, 2, 4, then this
constexpr int64_t kOurs = int64_t(1) << 62;             ///< Others who ask with TIMESYNC (RoundTrip) count from the time, far below
constexpr int64_t kNoClock = int64_t(1) << 61;          ///< ns: 73 years since the start
} // namespace

void Ways::remove(Id way)
{
    _ways.erase(way);
    std::erase_if(_pairs, [way](const auto &entry) { return entry.first.first == way || entry.first.second == way; });
    _judge();
}

void Ways::forget(Id way)
{
    if (const auto found = _ways.find(way); found != _ways.end()) {
        found->second = {};
    }
}

std::vector<Ways::Question> Ways::ask(Time now, const std::vector<Id> &open, std::optional<Id> deaf)
{
    std::vector<Question> questions;
    // After a pause of the engine nobody was asked meanwhile, and the answer on the fastest way comes first
    const bool paused = _lastRound && now - *_lastRound >= kPause;
    _lastRound = now;
    for (auto &[id, way] : _ways) {
        if (paused || open.size() < 2 || std::find(open.begin(), open.end(), id) == open.end()) {
            way.asking.reset();
        }
    }
    if (_ways.size() < 2 && !deaf) {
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
        if (_ways.size() > 1 && (way.uid.empty() || _two) && --way.wait <= 0) {
            question.number = true;
            way.wait = way.tries < 3 ? 1 << way.tries : kMostWait;
            ++way.tries;
        }
        std::erase_if(way.asked, [&](const Asked &one) { return now - one.sent > kTooLate; });
        if (open.size() > 1 || id == deaf) {    // one clock alone says nothing, but that somebody answers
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

std::string Ways::number(Id way) const
{
    const auto found = _ways.find(way);
    return found != _ways.end() ? found->second.uid : std::string();
}

bool Ways::answered(Id way) const
{
    const auto found = _ways.find(way);
    return found != _ways.end() && found->second.answered;
}

void Ways::_judge()
{
    bool two = false;
    bool same = true;                           // all are seen to be one, not only not known. Also when only one is left
    for (auto one = _ways.begin(); one != _ways.end(); ++one) {
        for (auto other = std::next(one); other != _ways.end(); ++other) {
            const Way &a = one->second, &b = other->second;
            Pair &pair = _pairs[{one->first, other->first}];
            bool sameHere = !a.uid.empty() && a.uid == b.uid;
            if (!a.uid.empty() && !b.uid.empty() && a.uid != b.uid) {
                pair.two = true;
            }
            // Only what was asked at the same time: a vehicle that starts again has another clock afterwards
            if (!a.clock || !b.clock || a.clock->round != b.clock->round) {
                sameHere = sameHere && pair.apart == Nanoseconds::zero();
            } else if (const Nanoseconds apart = std::max(a.clock->least - b.clock->most, b.clock->least - a.clock->most); apart > kSameClock) {
                pair.two = true;
                pair.apart = std::max(pair.apart, apart);
                sameHere = false;
            } else if (pair.apart != Nanoseconds::zero()) {
                // Slow answers say little: would these have shown the difference that was there?
                const Nanoseconds unsure = a.clock->most - a.clock->least + b.clock->most - b.clock->least;
                sameHere = sameHere && pair.apart - unsure > kSameClock;
            }
            if (sameHere) {
                pair = {};
            }
            two = two || pair.two;
            same = same && sameHere;
        }
    }
    if (two || same) {                          // else it stays as it was
        _two = two;
    }
}

} // namespace dh
