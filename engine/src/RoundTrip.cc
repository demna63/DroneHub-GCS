#include "RoundTrip.h"

#include <algorithm>

namespace dh {

RoundTrip::RoundTrip(Engine &engine, std::function<Time()> now) : RoundTrip(engine, Config(), std::move(now)) {}

RoundTrip::RoundTrip(Engine &engine, Config config, std::function<Time()> now) : _engine(engine), _config(config), _now(std::move(now))
{
    // Another program with our id counts from another number
    _last = std::chrono::duration_cast<std::chrono::nanoseconds>(_now().time_since_epoch()).count();
    _listener = _engine.listen({.componentId = MAV_COMP_ID_AUTOPILOT1, .messageId = MAVLINK_MSG_ID_TIMESYNC, .certain = true},
                               [this](const mavlink_message_t &message, Engine::LinkId) { _received(message); });
}

RoundTrip::~RoundTrip() { _engine.unlisten(_listener); }

void RoundTrip::begin(uint8_t systemId)
{
    Known &known = _known[systemId];
    if (known.users++ == 0) {
        known.toAsk = _config.atOnce;
    }
}

void RoundTrip::end(uint8_t systemId)
{
    const auto found = _known.find(systemId);
    if (found != _known.end() && found->second.users > 0) {
        --found->second.users;
    }
}

std::optional<RoundTrip::Duration> RoundTrip::measured(uint8_t systemId) const
{
    const auto found = _known.find(systemId);
    if (found == _known.end() || found->second.answers.empty()) {
        return {};
    }
    return std::ranges::max(found->second.answers);
}

RoundTrip::Duration RoundTrip::wait(uint8_t systemId, int before) const
{
    if (const auto trip = measured(systemId)) {
        return std::clamp(2 * *trip, _config.least, _config.most);
    }
    Duration wait = _config.least;
    for (; before > 0 && wait < _config.most; --before) {
        wait *= 2;
    }
    return std::min(wait, _config.most);
}

bool RoundTrip::slow(uint8_t systemId) const
{
    const auto trip = measured(systemId);
    return trip && 2 * *trip > _config.most;
}

void RoundTrip::_received(const mavlink_message_t &message)
{
    mavlink_timesync_t values;
    mavlink_msg_timesync_decode(&message, &values);
    const Engine::Config &us = _engine.config();
    // tc1 is 0 in a question of the vehicle to us
    if (values.tc1 == 0 || (values.target_system != 0 && values.target_system != us.systemId)
        || (values.target_component != 0 && values.target_component != us.componentId)) {
        return;
    }
    const auto known = _known.find(message.sysid);
    if (known == _known.end()) {
        return;
    }
    auto &questions = known->second.questions;
    const auto question = questions.find(values.ts1);
    if (question == questions.end()) {
        return;
    }
    const auto trip = std::chrono::duration_cast<Duration>(_now() - question->second);
    questions.erase(question);
    if (trip > _config.forgotten) {
        return;
    }
    known->second.answers.push_back(trip);
    if (known->second.answers.size() > _config.of) {
        known->second.answers.pop_front();
    }
}

void RoundTrip::tick()
{
    const Time now = _now();
    for (auto &[systemId, known] : _known) {
        const auto vehicle = _engine.vehicle(systemId);
        if (!vehicle || vehicle->lost || vehicle->twoAddresses || vehicle->sameId || vehicle->link != known.link) {
            known.answers.clear();
            known.questions.clear();
            known.toAsk = _config.atOnce;
            known.link = vehicle ? vehicle->link : 0;
            if (!vehicle || vehicle->lost || vehicle->twoAddresses || vehicle->sameId) {
                continue;
            }
        }
        std::erase_if(known.questions, [&](const auto &one) { return now - one.second > _config.forgotten; });
        if (known.users == 0) {
            continue;
        }
        if (known.toAsk == 0 && now - known.asked >= _config.every) {
            known.toAsk = 1;
        }
        for (; known.toAsk > 0; --known.toAsk) {
            mavlink_timesync_t values{};
            values.ts1 = ++_last;
            values.target_system = systemId;
            values.target_component = MAV_COMP_ID_AUTOPILOT1;
            mavlink_message_t message{};
            (void) mavlink_msg_timesync_encode(0, 0, &message, &values);
            known.asked = now;
            if (!_engine.send(message)) {
                break;                          // the link does not take it now: at the next tick again
            }
            known.questions[values.ts1] = now;
        }
    }
}

} // namespace dh
