#include "CommandSender.h"

#include <algorithm>
#include <deque>
#include <list>
#include <map>
#include <utility>
#include <vector>

#include "Identity.h"

namespace dh {

namespace {

using Reason = CommandSender::Reason;
using Why = CommandSender::Why;

Why notHeardLately() { return {Reason::NotHeardLately, "how the vehicle is now is not known: nothing was heard of it lately"}; }

/// 0 or 1 and nothing else: by force ArduPilot arms without its checks, both stop the motors in the air, and at a number that
/// is not one its simulator ends
bool isPlainArmOrDisarm(const CommandSender::Order &order)
{
    return (order.params[0] == 0 || order.params[0] == 1)
        && std::all_of(order.params.begin() + 1, order.params.end(), [](float value) { return value == 0; });
}

} // namespace

/// An order that has begun, or that waits for its turn
struct CommandSender::Open
{
    Order order;
    Done done;
    bool once = false;
    Why stopped{};                  ///< why it is not sent any more

    int tries = 0;
    int refusedByLink = 0;          ///< since the last try
    Time given{};
    Time first{}, last{};           ///< when it was sent
    Time tried{};                   ///< also when the link has not taken it
    Time asked{};                   ///< for the state
    bool wasThere = false;          ///< the vehicle, since it began
    int number = 0;                 ///< of the order
    bool mixed = false;             ///< One with the same number was sent shortly before
    bool doubtful = false;          ///< An answer has come, but perhaps to that one

    // What the vehicle has said
    std::optional<uint8_t> result{};
    bool accepted = false;
    bool progress = false;
    Time progressUntil{};
    std::optional<Time> cancelled{};
    std::optional<Time> refused{};
    bool shows = false;             ///< it is so
    bool showsNot = false;          ///< it is not so, after the last sending, and after `refused`
};

struct CommandSender::Known
{
    /// A command that was sent. The answers come in the same order, so the next one belongs to the oldest
    struct Sending
    {
        int order = 0;
        Time last;                  ///< sent, or said to be in progress
    };
    struct Answer
    {
        Time time;
        uint8_t sequence = 0;
        uint16_t checksum = 0;
    };

    std::optional<Time> heard;      ///< its HEARTBEAT
    std::map<uint16_t, std::deque<Sending>> unanswered;
    std::optional<Time::duration> quickest;     ///< answer, when it was surely to that command
    std::deque<Answer> answers;     ///< of the last seconds, to know the copies that the link makes
    std::list<Open> open;
    std::list<Open> waiting;
    std::map<uint16_t, Time> lastSent;
    std::map<uint16_t, Time> doubts;        ///< until then one that is sent only once may still be on its way
};

bool CommandSender::onlyOnce(const Order &order)
{
    switch (order.command) {
    case MAV_CMD_COMPONENT_ARM_DISARM:
        return order.params[0] != 0;
    case MAV_CMD_NAV_TAKEOFF:
    case MAV_CMD_NAV_VTOL_TAKEOFF:
    case MAV_CMD_NAV_TAKEOFF_LOCAL:
    case MAV_CMD_MISSION_START:
        return true;
    default:
        return false;
    }
}

struct CommandSender::Work
{
    Work(Engine &engine, RoundTrip &roundTrip, Config config, std::function<Time()> now)
        : _engine(engine), _roundTrip(roundTrip), _config(config), _now(std::move(now))
    {
        // Here it is only written down; tick() decides
        const auto listen = [this](std::optional<uint32_t> id, void (Work::*what)(const mavlink_message_t &)) {
            _listeners.push_back(_engine.listen({.componentId = MAV_COMP_ID_AUTOPILOT1, .messageId = id, .certain = true},
                                                [this, what](const mavlink_message_t &message, Engine::LinkId) { (this->*what)(message); }));
        };
        listen({}, &Work::_any);
        listen(MAVLINK_MSG_ID_HEARTBEAT, &Work::_heartbeat);
        listen(MAVLINK_MSG_ID_COMMAND_ACK, &Work::_ack);
    }

    /// The engine and the round trip are not touched any more after it, and nobody is told anything
    void close();
    void send(Order order, Done done);
    bool open(uint8_t systemId, uint16_t command) const;
    void stop(uint8_t systemId, uint16_t command, const Why &why);
    void tick();

private:
    void _heartbeat(const mavlink_message_t &message);
    void _ack(const mavlink_message_t &message);
    void _any(const mavlink_message_t &message);
    void _takeOrders();
    void _take(Order order, Done done);
    void _begin(Known &known, Open one);
    void _transmit(Known &known, Open &one);
    void _askState(Open &one);
    std::optional<Result> _judge(Known &known, Open &one);      ///< Empty: it goes on
    void _judgeAll();
    void _afterStandstill();
    void _end(Known &known, Open &one, Result result);
    void _tell();
    Duration _arrivesWithin(uint8_t systemId) const;            ///< a command, and what the vehicle says after it

    Engine &_engine;
    RoundTrip &_roundTrip;
    const Config _config;
    const std::function<Time()> _now;
    std::vector<int> _listeners;
    std::map<uint8_t, Known> _known;
    std::deque<std::pair<Order, Done>> _ordered;        ///< not begun yet
    std::deque<std::pair<Done, Result>> _ended;         ///< nobody knows it yet
    bool _closed = false;
    bool _busy = false;                                 ///< _known is being read or changed. The engine may call back in the middle of it
    bool _telling = false;
    std::optional<Time> _ticked;
    int _orders = 0;
};

CommandSender::CommandSender(Engine &engine, RoundTrip &roundTrip, std::function<Time()> now)
    : CommandSender(engine, roundTrip, Config(), std::move(now))
{
}

CommandSender::CommandSender(Engine &engine, RoundTrip &roundTrip, Config config, std::function<Time()> now)
    : _work(std::make_shared<Work>(engine, roundTrip, config, std::move(now)))
{
}

CommandSender::~CommandSender() { _work->close(); }

// Each holds it until it is through
void CommandSender::send(Order order, Done done)
{
    const std::shared_ptr<Work> work = _work;
    work->send(std::move(order), std::move(done));
}

void CommandSender::tick()
{
    const std::shared_ptr<Work> work = _work;
    work->tick();
}

void CommandSender::stop(uint8_t systemId, uint16_t command, const Why &why) { _work->stop(systemId, command, why); }

bool CommandSender::open(uint8_t systemId, uint16_t command) const { return _work->open(systemId, command); }

void CommandSender::Work::close()
{
    _closed = true;
    for (const int listener : _listeners) {
        _engine.unlisten(listener);
    }
    for (const auto &[systemId, known] : _known) {
        for (size_t i = 0; i < known.open.size(); ++i) {
            _roundTrip.end(systemId);
        }
    }
}

bool CommandSender::Work::open(uint8_t systemId, uint16_t command) const
{
    const auto known = _known.find(systemId);
    const auto same = [command](const Open &one) { return one.order.command == command; };
    return known != _known.end()
        && (std::ranges::any_of(known->second.open, same) || std::ranges::any_of(known->second.waiting, same));
}

void CommandSender::Work::send(Order order, Done done)
{
    _ordered.emplace_back(std::move(order), std::move(done));
    if (_busy) {
        return;
    }
    _takeOrders();
    _tell();
}

void CommandSender::Work::_takeOrders()
{
    _busy = true;
    while (!_closed && !_ordered.empty()) {
        auto [order, done] = std::move(_ordered.front());
        _ordered.pop_front();
        _take(std::move(order), std::move(done));
    }
    _busy = false;
}

void CommandSender::Work::_take(Order order, Done done)
{
    const Time now = _now();
    const auto notSent = [&](Why why) {
        _ended.emplace_back(std::move(done), Result{.how = How::NotSent, .why = std::move(why)});
    };
    if (order.command == MAV_CMD_COMPONENT_ARM_DISARM && !isPlainArmOrDisarm(order)) {
        return notSent({Reason::NotAllowed, "only to arm or to disarm, and not by force"});
    }
    if (order.command == MAV_CMD_REQUEST_MESSAGE && order.params[1] != 0 && !order.isAnswer) {
        return notSent({Reason::NotAllowed, "it is not said which of these messages is the answer"});
    }
    if (!_engine.vehicle(order.systemId)) {
        return notSent({Reason::NoVehicle, Engine::Sent{Engine::Sent::Why::NoVehicle}.text()});
    }
    Known &known = _known[order.systemId];
    order.evenIfSilent &= !onlyOnce(order);
    if (!order.evenIfSilent && (!known.heard || now - *known.heard > _config.old)) {
        return notSent(notHeardLately());
    }
    Open one{.order = std::move(order), .done = {}};
    one.given = now;
    one.once = onlyOnce(one.order);
    one.order.urgent |= one.order.command == MAV_CMD_COMPONENT_ARM_DISARM && !one.once;
    const uint16_t command = one.order.command;
    if (one.once) {
        const auto doubt = known.doubts.find(command);
        if (doubt != known.doubts.end()) {
            if (now < doubt->second) {
                return notSent({Reason::MayStillArrive, "the one before may still arrive"});
            }
            known.doubts.erase(doubt);
        }
        if (known.open.size() >= _config.mostOpen) {
            return notSent({Reason::TooMany, "too many commands are open"});       // later nobody expects it any more
        }
    }
    if (open(one.order.systemId, command)) {
        if (one.once || !one.order.newest) {
            return notSent({Reason::StillOpen, "the answer to the one before is still open"});
        }
        const auto same = [command](const Open &other) { return other.order.command == command; };
        for (std::list<Open> *const list : {&known.open, &known.waiting}) {
            for (Open &other : *list) {
                if (same(other)) {
                    _end(known, other, {.how = other.tries > 0 ? How::Replaced : How::NotSent, .why = {Reason::Newer, "a newer one has replaced it"}});
                }
            }
        }
        std::erase_if(known.open, same);
        std::erase_if(known.waiting, same);
    }
    one.done = std::move(done);
    if (known.open.size() < _config.mostOpen || one.order.urgent) {
        _begin(known, std::move(one));
    } else {
        known.waiting.push_back(std::move(one));
    }
}

void CommandSender::Work::stop(uint8_t systemId, uint16_t command, const Why &why)
{
    const auto known = _known.find(systemId);
    if (known == _known.end()) {
        return;
    }
    for (std::list<Open> *const list : {&known->second.open, &known->second.waiting}) {
        for (Open &one : *list) {
            if (one.order.command == command && one.stopped.empty()) {
                one.stopped = why;
            }
        }
    }
}

void CommandSender::Work::_begin(Known &known, Open one)
{
    const uint8_t systemId = one.order.systemId;
    const Time now = _now();
    _roundTrip.begin(systemId);
    const auto before = known.lastSent.find(one.order.command);
    one.mixed = before != known.lastSent.end() && now - before->second <= 2 * _roundTrip.wait(systemId);
    one.number = ++_orders;
    known.open.push_back(std::move(one));
    _transmit(known, known.open.back());
    if (_closed) {
        return;
    }
    if (const auto result = _judge(known, known.open.back())) {
        _end(known, known.open.back(), *result);
        known.open.pop_back();
    }
}

void CommandSender::Work::_transmit(Known &known, Open &one)
{
    const Time now = _now();
    one.tried = now;
    mavlink_command_long_t values{};
    values.target_system = one.order.systemId;
    values.target_component = MAV_COMP_ID_AUTOPILOT1;       // ArduPilot does it for any other one, too
    values.command = one.order.command;
    values.param1 = one.order.params[0];
    values.param2 = one.order.params[1];
    values.param3 = one.order.params[2];
    values.param4 = one.order.params[3];
    values.param5 = one.order.params[4];
    values.param6 = one.order.params[5];
    values.param7 = one.order.params[6];
    mavlink_message_t message{};
    (void) mavlink_msg_command_long_encode(0, 0, &message, &values);
    const bool sent = bool(_engine.send(message));      // the link may close at this, and somebody may end us
    if (_closed) {
        return;
    }
    if (!sent) {
        ++one.refusedByLink;
        return;
    }
    if (one.tries++ == 0) {
        one.first = now;
    }
    one.refusedByLink = 0;
    one.last = now;
    one.showsNot = false;
    known.lastSent[one.order.command] = now;
    known.unanswered[one.order.command].push_back({one.number, now});
    if (one.order.isSo) {
        _askState(one);
    }
}

void CommandSender::Work::_askState(Open &one)
{
    one.asked = _now();
    (void) _engine.send(requestMessage(one.order.systemId, MAVLINK_MSG_ID_HEARTBEAT));
}

CommandSender::Duration CommandSender::Work::_arrivesWithin(uint8_t systemId) const
{
    return _roundTrip.measured(systemId).value_or(_roundTrip.wait(systemId));
}

void CommandSender::Work::_heartbeat(const mavlink_message_t &message)
{
    mavlink_heartbeat_t values;
    mavlink_msg_heartbeat_decode(&message, &values);
    const Time now = _now();
    const State state{.armed = (values.base_mode & MAV_MODE_FLAG_SAFETY_ARMED) != 0, .mode = values.custom_mode};
    Known &known = _known[message.sysid];
    known.heard = now;
    const Duration trip = _arrivesWithin(message.sysid);
    for (Open &one : known.open) {
        if (one.tries == 0 || !one.order.isSo) {
            continue;
        }
        // Until then it may have left before the command came, unless the command was answered
        if (one.order.isSo(state)) {
            one.shows |= one.result || now - one.first >= trip;
        } else {
            // A refusal so soon after another command is perhaps the second one to that: then this one may still be on its way
            one.showsNot |= (one.refused && !one.mixed) || now - one.last >= trip;
        }
    }
}

/// The answer to REQUEST_MESSAGE is the message
void CommandSender::Work::_any(const mavlink_message_t &message)
{
    const auto known = _known.find(message.sysid);
    if (known == _known.end()) {
        return;
    }
    for (Open &one : known->second.open) {
        one.shows |= one.tries > 0 && one.order.command == MAV_CMD_REQUEST_MESSAGE && one.order.params[0] == float(message.msgid)
            && (!one.order.isAnswer || one.order.isAnswer(message));
    }
}

void CommandSender::Work::_ack(const mavlink_message_t &message)
{
    mavlink_command_ack_t values;
    mavlink_msg_command_ack_decode(&message, &values);
    const Engine::Config &us = _engine.config();
    const auto known = _known.find(message.sysid);
    // Both autopilots name whom they answer. PX4 answers its own commands to 0/0
    if (known == _known.end() || values.target_system != us.systemId || values.target_component != us.componentId) {
        return;
    }
    // Many here ask for messages, this class for the HEARTBEAT, and the answer does not say for which one
    if (values.command == MAV_CMD_REQUEST_MESSAGE) {
        return;
    }
    const Time now = _now();
    const Duration late = 2 * _roundTrip.wait(message.sysid);
    std::deque<Known::Answer> &answers = known->second.answers;
    std::erase_if(answers, [&](const Known::Answer &answer) { return now - answer.time >= late; });
    if (std::ranges::any_of(answers, [&](const Known::Answer &answer) { return answer.sequence == message.seq && answer.checksum == message.checksum; })) {
        return;
    }
    answers.push_back({now, message.seq, message.checksum});
    std::deque<Known::Sending> &unanswered = known->second.unanswered[values.command];
    std::erase_if(unanswered, [&](const Known::Sending &sending) { return now - sending.last >= late; });

    const auto found = std::ranges::find_if(known->second.open, [&](const Open &one) { return one.tries > 0 && one.order.command == values.command; });
    const bool isOpen = found != known->second.open.end();
    std::optional<Time::duration> &quickest = known->second.quickest;
    if (isOpen && !found->mixed && found->tries == 1) {
        quickest = std::min(quickest.value_or(Time::duration::max()), now - found->first);
    }
    const std::optional<int> to = unanswered.empty() ? std::nullopt : std::optional(unanswered.front().order);
    if (to && values.result == MAV_RESULT_IN_PROGRESS) {
        unanswered.front().last = now;
    } else if (to) {
        unanswered.pop_front();
    }
    if (!isOpen) {
        return;
    }
    Open &one = *found;
    // One before has no answer yet, and may never get one. If this is its answer, it says nothing about the new one; the
    // HEARTBEAT decides, or the next answer. Or it comes too soon: the link has made two of the command before, and this is the
    // second answer to it
    if ((to && *to != one.number) || (one.mixed && quickest && now - one.first < *quickest / 2)) {
        one.doubtful = true;
        // What nobody can see the end of may break when it is sent again: a calibration begins anew
        if (values.result == MAV_RESULT_IN_PROGRESS && !one.order.isSo) {
            one.progress = true;
            one.progressUntil = now + std::max(_config.progress, _roundTrip.wait(message.sysid));
        }
        return;
    }
    switch (values.result) {
    case MAV_RESULT_ACCEPTED:
        one.accepted = true;
        one.refused.reset();
        one.cancelled.reset();
        if (one.progress) {
            one.last = now;             // it has ended just now, and shows it soon
        }
        break;
    case MAV_RESULT_IN_PROGRESS:
        one.progress = true;
        one.progressUntil = now + std::max(_config.progress, _roundTrip.wait(message.sysid));
        one.cancelled.reset();          // PX4 has begun again
        one.refused.reset();            // that was about a copy
        break;
    case MAV_RESULT_CANCELLED:
        one.cancelled = now;
        break;
    default:
        // About a copy of what it does or has done
        if (one.accepted || (one.progress && values.result == MAV_RESULT_TEMPORARILY_REJECTED)) {
            return;
        }
        one.refused = now;
        one.showsNot = false;
        break;
    }
    one.result = values.result;
}

std::optional<CommandSender::Result> CommandSender::Work::_judge(Known &known, Open &one)
{
    const Time now = _now();
    const uint8_t systemId = one.order.systemId;
    const auto ends = [&one](How how, const Why &why = {}) { return Result{.how = how, .result = one.result, .why = why, .sent = one.tries}; };

    if (one.shows || (one.accepted && !one.order.isSo)) {
        return ends(How::Done);
    }
    const auto vehicle = _engine.vehicle(systemId);
    const bool lost = !vehicle || vehicle->lost;
    if (lost && one.wasThere) {
        return ends(one.tries > 0 ? How::Unknown : How::NotSent, {Reason::Lost, "the vehicle is lost"});
    }
    one.wasThere |= !lost;

    const bool linkRefuses = one.refusedByLink > 0 && (one.once || one.refusedByLink >= one.order.most);
    if (one.tries == 0) {
        if (!one.stopped.empty()) {
            return ends(How::NotSent, one.stopped);
        }
        if (linkRefuses) {
            return ends(How::NotSent, {Reason::LinkRefuses, "the link does not take it"});
        }
        if (now - one.tried >= _config.refusedAgain) {
            _transmit(known, one);
        }
        return {};
    }
    if (one.refused) {
        if (one.showsNot || !one.order.isSo) {
            return ends(How::Refused);
        }
        if (now - *one.refused >= _roundTrip.wait(systemId)) {
            return ends(How::Unknown, {Reason::RefusedNotShown, "the vehicle has refused it, but does not show how it is now"});
        }
    }
    if (one.order.isSo && now - one.asked >= _config.askState) {
        _askState(one);
    }
    if (_closed || one.refused) {
        return {};
    }
    if (one.cancelled) {
        return now - *one.cancelled >= _roundTrip.wait(systemId) ? std::optional(ends(How::Refused)) : std::nullopt;
    }
    if (one.progress && !one.accepted) {
        return now >= one.progressUntil ? std::optional(ends(How::Unknown, {Reason::SaysNothingMore, "the vehicle has begun, and says nothing more"})) : std::nullopt;
    }
    if (now - one.last < _roundTrip.wait(systemId, one.tries - 1)) {
        return {};
    }
    if (!one.stopped.empty()) {
        return ends(one.stopped.reason == Reason::StoodStill ? How::Unknown : How::Replaced, one.stopped);
    }
    if (!one.once && !one.progress && one.tries < one.order.most && !linkRefuses) {
        if (one.refusedByLink == 0 || now - one.tried >= _config.refusedAgain) {
            _transmit(known, one);
        }
        return {};
    }
    if (!one.showsNot) {
        return ends(How::Unknown, {Reason::NotShown, "the vehicle does not show it"});
    }
    // Accepted, but not done: that was perhaps a second answer to the command before
    if (one.once && (!one.accepted || one.mixed)) {
        return ends(How::Unknown, one.doubtful || one.accepted ? Why(Reason::AnswerToOlder, "the answer is perhaps to the command before: it may still arrive")
                                                                      : Why(Reason::NoAnswerMayArrive, "the vehicle does not answer: it may still arrive"));
    }
    return ends(How::NotDone, one.accepted ? Why(Reason::NotDone, "the vehicle has accepted it, but does not do it")
                                            : Why(Reason::NoAnswer, "the vehicle does not answer"));
}

void CommandSender::Work::_end(Known &known, Open &one, Result result)
{
    const uint8_t systemId = one.order.systemId;
    result.result = one.result;
    result.sent = one.tries;
    if (one.once && one.tries > 0 && ((!one.accepted && !one.refused) || one.mixed) && (result.how == How::Unknown || result.how == How::Replaced)) {
        known.doubts[one.order.command] = _now() + 2 * _roundTrip.wait(systemId);
    }
    if (std::ranges::any_of(known.open, [&one](const Open &other) { return &other == &one; })) {
        _roundTrip.end(systemId);
    }
    _ended.emplace_back(std::move(one.done), std::move(result));
}

void CommandSender::Work::tick()
{
    if (_busy) {
        return;
    }
    _busy = true;
    _afterStandstill();
    _judgeAll();
    _busy = false;
    _takeOrders();
    _tell();
}

/// The computer slept, or something held this thread. The pilot may have taken over meanwhile, so what has no answer yet is not
/// repeated. Its answer may be waiting to be read: it gets the time of one
void CommandSender::Work::_afterStandstill()
{
    const Time now = _now();
    const Time before = std::exchange(_ticked, now).value_or(now);
    if (now - before < _config.standstill) {
        return;
    }
    for (auto &[systemId, known] : _known) {
        for (std::list<Open> *const list : {&known.open, &known.waiting}) {
            for (Open &one : *list) {
                if (one.given > before) {
                    continue;               // given since then, and only tick() has not come yet
                }
                one.stopped = {Reason::StoodStill, "the program stood still, and it is not sent again"};
                one.last = now;
            }
        }
    }
}

void CommandSender::Work::_judgeAll()
{
    const Time now = _now();
    for (auto &[systemId, known] : _known) {
        for (auto one = known.open.begin(); one != known.open.end();) {
            const auto result = _judge(known, *one);
            if (_closed) {
                return;
            }
            if (result) {
                _end(known, *one, *result);
                one = known.open.erase(one);
            } else {
                ++one;
            }
        }
        while (!known.waiting.empty() && known.open.size() < _config.mostOpen) {
            Open next = std::move(known.waiting.front());
            known.waiting.pop_front();
            if (!next.stopped.empty()) {
                _end(known, next, {.how = How::NotSent, .why = next.stopped});
                continue;
            }
            if (!next.order.evenIfSilent && (!known.heard || now - *known.heard > _config.old)) {
                _end(known, next, {.how = How::NotSent, .why = notHeardLately()});
                continue;
            }
            _begin(known, std::move(next));
            if (_closed) {
                return;
            }
        }
    }
}

/// Who is told may send the next one, or end us
void CommandSender::Work::_tell()
{
    if (_telling) {
        return;
    }
    _telling = true;
    while (!_closed && !_ended.empty()) {
        const auto [done, result] = std::move(_ended.front());
        _ended.pop_front();
        done(result);
    }
    _telling = false;
}

} // namespace dh
