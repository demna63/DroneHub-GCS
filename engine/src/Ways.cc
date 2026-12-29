#include "Ways.h"

#include <algorithm>

namespace dh {

namespace {
constexpr std::chrono::milliseconds kSameClock{50};     ///< The clocks of one vehicle on two ways agreed within 21 ms (docs/B11_DUAL_LINK_PLAN_ka.md)
constexpr std::chrono::milliseconds kDeafAfter{3500};   ///< without an answer; like the heartbeat, Engine::Config::lostAfter
constexpr std::chrono::milliseconds kDoubt{1500};       ///< without an answer: from here on the way is asked more often
constexpr std::chrono::milliseconds kAgain{250};        ///< that often, until it answers or is deaf
constexpr std::chrono::milliseconds kSureClock{200};    ///< so far apart two clocks may be at most to be surely the same: slow answers say little
constexpr size_t kRounds = 10;                          ///< that are compared
constexpr int kMoreMissing = 4;                         ///< of them, and twice as many as on the other way, for one that is worse
constexpr std::chrono::seconds kTooLate{10};            ///< an answer
constexpr std::chrono::seconds kPause{2};               ///< between two rounds, which are a second apart
constexpr int kMostWait = 10;                           ///< seconds until the number is asked for again: 1, 2, 4, then this
constexpr int kMostTries = 10;                          ///< once a second, for one that has said it before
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
        const std::string old = found->second.uid.empty() ? found->second.old : found->second.uid;
        found->second = {};
        found->second.old = old;
        for (auto &[ways, pair] : _pairs) {
            pair.sameClock = pair.sameClock && ways.first != way && ways.second != way;
        }
    }
}

std::vector<Ways::Question> Ways::ask(Time now, const std::vector<Id> &open, std::optional<Id> deaf)
{
    std::vector<Question> questions;
    // After a pause of the engine nobody was asked meanwhile, and the answer on the fastest way comes first
    const bool paused = _lastRound && now - *_lastRound >= kPause;
    _lastRound = now;
    for (auto &[id, way] : _ways) {
        if (paused || (open.size() < 2 && !_askOnlyWay) || std::find(open.begin(), open.end(), id) == open.end()) {
            way.asking.reset();
        }
        if (paused) {
            way.rounds.clear();
        }
    }
    if (_ways.size() < 2 && !deaf && !_askOnlyWay) {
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
            // One that has a number can say it: until then a deaf way cannot be left, nor this one be taken instead of one
            way.wait = !way.old.empty() && way.tries < kMostTries ? 1 : way.tries < 3 ? 1 << way.tries : kMostWait;
            ++way.tries;
        }
        std::erase_if(way.asked, [&](const Asked &one) { return now - one.sent > kTooLate; });
        if (open.size() > 1 || id == deaf || _askOnlyWay) {    // one clock alone says nothing, but that somebody answers
            question.clock = _ask(way, _round, now);
            way.asking = way.asking.value_or(now);
            way.rounds.push_back({_round, now, false});
            if (way.rounds.size() > kRounds + 2) {      // the last two may still be answered
                way.rounds.pop_front();
            }
        }
        if (question.number || question.clock) {
            questions.push_back(question);
        }
    }
    return questions;
}

std::vector<Ways::Question> Ways::askAgain(Time now, const std::vector<Id> &open)
{
    std::vector<Question> questions;
    for (const Id id : open) {
        const auto found = _ways.find(id);
        // One that never answers is not in doubt: works() says so
        if (!_answers || found == _ways.end() || !found->second.asking || found->second.asked.empty()) {
            continue;
        }
        Way &way = found->second;
        const auto missing = now - std::max(*way.asking, way.answered.value_or(*way.asking));
        if (missing >= kDoubt && missing < kDeafAfter && now - way.asked.back().sent >= kAgain) {
            questions.push_back({id, false, _ask(way, 0, now)});
        }
    }
    return questions;
}

int64_t Ways::_ask(Way &way, int round, Time now)
{
    _last = std::max(_last + 1, kOurs + int64_t(Nanoseconds(now.time_since_epoch()).count()));
    way.asked.push_back({_last, round, now});
    return _last;
}

void Ways::saysNumber(Id way, const std::string &uid)
{
    const auto found = _ways.find(way);
    if (found == _ways.end()) {
        return;
    }
    if (uid.empty()) {
        found->second.old.clear();              // somebody else, or it was never one to go by
        return;
    }
    found->second.uid = uid;
    _judge();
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
        if (!found->second.answered || now - *found->second.answered >= kDeafAfter) {
            found->second.tries = found->second.wait = 0;       // it may not have heard the question for its number
        }
        for (Round &one : found->second.rounds) {
            one.answered = one.answered || one.round == was.round;
        }
        found->second.answered = now;
        _answers = true;
    }
    auto &clock = found->second.clock;
    if (was.round > 0 && now - was.sent <= kTooLate && tc1 > 0 && tc1 < kNoClock && (!clock || clock->round < was.round)) {
        const Nanoseconds said{tc1};
        clock = Clock{was.round, said - now.time_since_epoch(), said - was.sent.time_since_epoch()};
        _judge();
    }
    return true;
}

bool Ways::same(Id one, Id other) const
{
    const auto a = _ways.find(one), b = _ways.find(other);
    if (a == _ways.end() || b == _ways.end()) {
        return false;
    }
    if (!a->second.uid.empty() && !b->second.uid.empty()) {
        return a->second.uid == b->second.uid;
    }
    const auto said = [](const Way &way) { return way.uid.empty() ? way.old : way.uid; };
    const auto pair = _pairs.find(std::minmax(one, other));
    return !said(a->second).empty() && said(a->second) == said(b->second) && pair != _pairs.end() && pair->second.sameClock && !pair->second.two;
}

bool Ways::worse(Id way, Id other, Time now) const
{
    const auto a = _ways.find(way), b = _ways.find(other);
    if (a == _ways.end() || b == _ways.end()) {
        return false;
    }
    size_t rounds = 0;
    int missing = 0, missingThere = 0;
    for (auto one = a->second.rounds.rbegin(); one != a->second.rounds.rend() && rounds < kRounds; ++one) {
        const auto there = std::find_if(b->second.rounds.begin(), b->second.rounds.end(), [&](const Round &round) { return round.round == one->round; });
        if (there == b->second.rounds.end() || now - one->sent < kDoubt) {
            continue;
        }
        ++rounds;
        missing += !one->answered;
        missingThere += !there->answered;
    }
    return missing >= kMoreMissing + 2 * missingThere;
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

std::optional<Ways::Time> Ways::answered(Id way) const
{
    const auto found = _ways.find(way);
    return found != _ways.end() ? found->second.answered : std::nullopt;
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
            const bool sameRound = a.clock && b.clock && a.clock->round == b.clock->round;
            const bool sure = sameRound && std::max(a.clock->most - b.clock->least, b.clock->most - a.clock->least) <= kSureClock;
            const bool sameClock = !pair.two && (pair.sameClock || sure);
            if (sameHere) {
                pair = {};
            }
            pair.sameClock = sameClock;
            two = two || pair.two;
            same = same && sameHere;
        }
    }
    if (two || same) {                          // else it stays as it was
        _two = two;
    }
}

} // namespace dh
