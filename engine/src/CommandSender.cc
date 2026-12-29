#include "CommandSender.h"

#include <algorithm>

#include "Identity.h"

namespace dh {

namespace {

constexpr const char *kWaits = "the answer to the one before is still open";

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

    int tries = 0;
    int refusedByLink = 0;          ///< since the last try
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
    std::deque<Answer> answers;     ///< of the last seconds, to know the copies that the link makes
    std::list<Open> open;
    std::list<Open> waiting;
    std::map<uint16_t, Time> lastSent;
    std::map<uint16_t, Time> doubts;        ///< until then one that is sent only once may still be on its way
};

CommandSender::CommandSender(Engine &engine, RoundTrip &roundTrip, std::function<Time()> now)
    : CommandSender(engine, roundTrip, Config(), std::move(now))
{
}

CommandSender::CommandSender(Engine &engine, RoundTrip &roundTrip, Config config, std::function<Time()> now)
    : _engine(engine), _roundTrip(roundTrip), _config(config), _now(std::move(now))
{
    _listeners.push_back(_engine.listen({.componentId = MAV_COMP_ID_AUTOPILOT1, .certain = true},
                                        [this](const mavlink_message_t &message, Engine::LinkId) { _any(message); }));
    // Here it is only written down; tick() decides
    _listeners.push_back(_engine.listen({.componentId = MAV_COMP_ID_AUTOPILOT1, .messageId = MAVLINK_MSG_ID_HEARTBEAT, .certain = true},
                                        [this](const mavlink_message_t &message, Engine::LinkId) { _heartbeat(message); }));
    _listeners.push_back(_engine.listen({.componentId = MAV_COMP_ID_AUTOPILOT1, .messageId = MAVLINK_MSG_ID_COMMAND_ACK, .certain = true},
                                        [this](const mavlink_message_t &message, Engine::LinkId) { _ack(message); }));
}

CommandSender::~CommandSender()
{
    for (const int listener : _listeners) {
        _engine.unlisten(listener);
    }
    for (const auto &[systemId, known] : _known) {
        for (size_t i = 0; i < known.open.size(); ++i) {
            _roundTrip.end(systemId);
        }
    }
}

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

bool CommandSender::open(uint8_t systemId, uint16_t command) const
{
    const auto known = _known.find(systemId);
    const auto same = [command](const Open &one) { return one.order.command == command; };
    return known != _known.end()
        && (std::ranges::any_of(known->second.open, same) || std::ranges::any_of(known->second.waiting, same));
}

void CommandSender::send(Order order, Done done)
{
    const Time now = _now();
    const auto notSent = [&](const char *why) {
        _ended.emplace_back(std::move(done), Result{.how = How::NotSent, .why = why});
        _tell();
    };
    if (order.command == MAV_CMD_COMPONENT_ARM_DISARM && !isPlainArmOrDisarm(order)) {
        return notSent("only to arm or to disarm, and not by force");
    }
    if (!_engine.vehicle(order.systemId)) {
        return notSent(Engine::Sent{Engine::Sent::Why::NoVehicle}.text());
    }
    Known &known = _known[order.systemId];
    order.evenIfSilent &= !onlyOnce(order);
    if (!order.evenIfSilent && (!known.heard || now - *known.heard > _config.old)) {
        return notSent("how the vehicle is now is not known: nothing was heard of it lately");
    }
    Open one{.order = std::move(order), .done = {}};
    one.once = onlyOnce(one.order);
    one.order.urgent |= one.order.command == MAV_CMD_COMPONENT_ARM_DISARM && !one.once;
    const uint16_t command = one.order.command;
    if (one.once) {
        const auto doubt = known.doubts.find(command);
        if (doubt != known.doubts.end()) {
            if (now < doubt->second) {
                return notSent("the one before may still arrive");
            }
            known.doubts.erase(doubt);
        }
        if (known.open.size() >= _config.mostOpen) {
            return notSent("too many commands are open");       // later nobody expects it any more
        }
    }
    if (open(one.order.systemId, command)) {
        if (one.once || !one.order.newest) {
            return notSent(kWaits);
        }
        const auto same = [command](const Open &other) { return other.order.command == command; };
        for (std::list<Open> *const list : {&known.open, &known.waiting}) {
            for (Open &other : *list) {
                if (same(other)) {
                    _end(known, other, {.how = other.tries > 0 ? How::Replaced : How::NotSent, .why = "a newer one has replaced it"});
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
    _tell();
}

void CommandSender::_begin(Known &known, Open one)
{
    const uint8_t systemId = one.order.systemId;
    const Time now = _now();
    _roundTrip.begin(systemId);
    const auto before = known.lastSent.find(one.order.command);
    one.mixed = before != known.lastSent.end() && now - before->second <= 2 * _roundTrip.wait(systemId);
    one.number = ++_orders;
    known.open.push_back(std::move(one));
    _transmit(known, known.open.back());
    if (const auto result = _judge(known, known.open.back())) {
        _end(known, known.open.back(), *result);
        known.open.pop_back();
    }
}

void CommandSender::_transmit(Known &known, Open &one)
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
    if (!_engine.send(message)) {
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

void CommandSender::_askState(Open &one)
{
    one.asked = _now();
    (void) _engine.send(requestMessage(one.order.systemId, MAVLINK_MSG_ID_HEARTBEAT));
}

CommandSender::Duration CommandSender::_arrivesWithin(uint8_t systemId) const
{
    return _roundTrip.measured(systemId).value_or(_roundTrip.wait(systemId));
}

void CommandSender::_heartbeat(const mavlink_message_t &message)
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
            one.showsNot |= one.refused || now - one.last >= trip;
        }
    }
}

/// The answer to REQUEST_MESSAGE is the message
void CommandSender::_any(const mavlink_message_t &message)
{
    const auto known = _known.find(message.sysid);
    if (known == _known.end()) {
        return;
    }
    for (Open &one : known->second.open) {
        one.shows |= one.tries > 0 && one.order.command == MAV_CMD_REQUEST_MESSAGE && one.order.params[0] == float(message.msgid);
    }
}

void CommandSender::_ack(const mavlink_message_t &message)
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
    // Too soon: the link has made two of the command before, and this is the second answer to it
    if (isOpen && found->mixed && now - found->first < _roundTrip.measured(message.sysid).value_or(Duration(0)) / 2) {
        found->doubtful = true;
        return;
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
    // HEARTBEAT decides, or the next answer
    if (to && *to != one.number) {
        one.doubtful = true;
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

std::optional<CommandSender::Result> CommandSender::_judge(Known &known, Open &one)
{
    const Time now = _now();
    const uint8_t systemId = one.order.systemId;
    const auto ends = [&one](How how, const char *why = "") { return Result{.how = how, .result = one.result, .why = why, .sent = one.tries}; };

    if (one.shows || (one.accepted && !one.order.isSo)) {
        return ends(How::Done);
    }
    const auto vehicle = _engine.vehicle(systemId);
    const bool lost = !vehicle || vehicle->lost;
    if (lost && one.wasThere) {
        return ends(one.tries > 0 ? How::Unknown : How::NotSent, "the vehicle is lost");
    }
    one.wasThere |= !lost;

    const bool linkRefuses = one.refusedByLink > 0 && (one.once || one.refusedByLink >= one.order.most);
    if (one.tries == 0) {
        if (linkRefuses) {
            return ends(How::NotSent, "the link does not take it");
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
            return ends(How::Unknown, "the vehicle has refused it, but does not show how it is now");
        }
    }
    if (one.order.isSo && now - one.asked >= _config.askState) {
        _askState(one);
    }
    if (one.refused) {
        return {};
    }
    if (one.cancelled) {
        return now - *one.cancelled >= _roundTrip.wait(systemId) ? std::optional(ends(How::Refused)) : std::nullopt;
    }
    if (one.progress && !one.accepted) {
        return now >= one.progressUntil ? std::optional(ends(How::Unknown, "the vehicle has begun, and says nothing more")) : std::nullopt;
    }
    if (now - one.last < _roundTrip.wait(systemId, one.tries - 1)) {
        return {};
    }
    if (!one.once && !one.progress && one.tries < one.order.most && !linkRefuses) {
        if (one.refusedByLink == 0 || now - one.tried >= _config.refusedAgain) {
            _transmit(known, one);
        }
        return {};
    }
    if (!one.showsNot) {
        return ends(How::Unknown, "the vehicle does not show it");
    }
    if (one.once && !one.accepted) {
        return ends(How::Unknown, one.doubtful ? "the answer is perhaps to the command before: it may still arrive"
                                               : "the vehicle does not answer: it may still arrive");
    }
    return ends(How::NotDone, one.accepted ? "the vehicle has accepted it, but does not do it" : "the vehicle does not answer");
}

void CommandSender::_end(Known &known, Open &one, Result result)
{
    const uint8_t systemId = one.order.systemId;
    result.result = one.result;
    result.sent = one.tries;
    if (one.once && one.tries > 0 && !one.accepted && !one.refused && (result.how == How::Unknown || result.how == How::Replaced)) {
        known.doubts[one.order.command] = _now() + 2 * _roundTrip.wait(systemId);
    }
    if (std::ranges::any_of(known.open, [&one](const Open &other) { return &other == &one; })) {
        _roundTrip.end(systemId);
    }
    _ended.emplace_back(std::move(one.done), std::move(result));
}

void CommandSender::tick()
{
    const Time now = _now();
    for (auto &[systemId, known] : _known) {
        std::erase_if(known.open, [&](Open &one) {
            const auto result = _judge(known, one);
            if (result) {
                _end(known, one, *result);
            }
            return result.has_value();
        });
        while (!known.waiting.empty() && known.open.size() < _config.mostOpen) {
            Open next = std::move(known.waiting.front());
            known.waiting.pop_front();
            if (!next.order.evenIfSilent && (!known.heard || now - *known.heard > _config.old)) {
                _end(known, next, {.how = How::NotSent, .why = "how the vehicle is now is not known: nothing was heard of it lately"});
                continue;
            }
            _begin(known, std::move(next));
        }
    }
    _tell();
}

/// Who is told may send the next one: then _known changes, so not while it is being read
void CommandSender::_tell()
{
    if (_telling) {
        return;
    }
    _telling = true;
    while (!_ended.empty()) {
        const auto [done, result] = std::move(_ended.front());
        _ended.pop_front();
        done(result);
    }
    _telling = false;
}

} // namespace dh
