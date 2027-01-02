#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include "CommandSender.h"
#include "Fake.h"
#include "CheckReason.h"

namespace fake {

using How = dh::CommandSender::How;
using Order = dh::CommandSender::Order;

constexpr uint16_t kArm = MAV_CMD_COMPONENT_ARM_DISARM;
constexpr uint16_t kMode = MAV_CMD_DO_SET_MODE;
constexpr uint32_t kPx4Takeoff = 4 << 16 | 2 << 24;

/// A vehicle that gets commands over a link that takes its time. It does what ArduCopter 4.7.3 and PX4 1.18.0 do (measured,
/// docs/B10_VEHICLE_PLAN_ka.md): it does not look at `confirmation`, and a copy is one more command
struct CommandVehicle : Vehicle
{
    std::chrono::milliseconds there{5}, back{5};        ///< the way to it and the way back
    bool does = true;                                   ///< what it accepts
    std::vector<uint8_t> answers;                       ///< MAV_RESULT, one for each command; then ACCEPTED
    bool saysTime = true;                               ///< answers TIMESYNC
    bool beats = true;
    std::function<bool(const mavlink_command_long_t &)> loses;      ///< on the way there
    bool losesAcks = false;
    bool answersQuestions = false;                      ///< also REQUEST_MESSAGE with a COMMAND_ACK, as the true ones do
    uint8_t station = 255, stationComponent = MAV_COMP_ID_MISSIONPLANNER;   ///< whom it answers

    std::vector<std::pair<uint32_t, std::string>> says; ///< its modes, for AVAILABLE_MODES one by one. Empty: it does not know the message
    std::vector<int> askedModes;                        ///< the indexes that came to it

    std::vector<mavlink_command_long_t> sent;           ///< by us, lost or not, without the questions for a message
    std::vector<mavlink_command_long_t> got;
    int flights = 0;                                    ///< it has left the ground
    int asked = 0;                                      ///< for its HEARTBEAT
};

/// The world of a CommandSender, in steps of 10 ms
struct CommandWorld : World
{
    std::shared_ptr<Wire> wire;
    CommandVehicle vehicle;
    dh::RoundTrip trip{engine, [this]() { return now; }};
    std::unique_ptr<dh::CommandSender> sender = std::make_unique<dh::CommandSender>(engine, trip, [this]() { return now; });
    std::multimap<dh::Engine::Time, std::function<void()>> later;
    std::vector<dh::CommandSender::Result> results;     ///< of order()
    dh::Engine::Time nextBeat{};
    std::function<void()> tick;                         ///< also of this one, at every step

    CommandWorld()
    {
        wire = link().first;
        run(1s);
        vehicle.sent.clear();
    }
    void run(std::chrono::milliseconds time)
    {
        for (auto passed = 0ms; passed < time; passed += 10ms) {
            now += 10ms;
            arrive();
            if (vehicle.beats && now >= nextBeat) {
                nextBeat = now + 1000ms;
                after(vehicle.back, [this, state = Vehicle(vehicle)]() mutable { beat(state); });
            }
            engine.tick();
            trip.tick();
            if (sender) {
                sender->tick();
            }
            if (tick) {
                tick();
            }
            take();
        }
    }
    void after(std::chrono::milliseconds time, std::function<void()> what) { later.emplace(now + time, std::move(what)); }
    void arrive()
    {
        while (!later.empty() && later.begin()->first <= now) {
            const auto what = std::move(later.begin()->second);
            later.erase(later.begin());
            what();
        }
    }
    /// As the vehicle was when it left there
    void beat(Vehicle &state)
    {
        state.status = vehicle.status;
        if (wire->handler) {
            wire->handler->received(state.heartbeat());
        }
        vehicle.status = state.status;
    }
    void order(Order what) { sender->send(std::move(what), [this](const auto &result) { checkReason(result.why); results.push_back(result); }); take(); }

    /// What has gone out is on its way now
    void take()
    {
        for (const mavlink_message_t &message : wire->takeSent()) {
            if (message.msgid == MAVLINK_MSG_ID_TIMESYNC && vehicle.saysTime) {
                mavlink_timesync_t values;
                mavlink_msg_timesync_decode(&message, &values);
                values.tc1 = 5;
                values.target_system = message.sysid;
                values.target_component = message.compid;
                after(vehicle.there + vehicle.back, [this, values]() {
                    speak([&](mavlink_message_t &answer) {
                        (void) mavlink_msg_timesync_encode_status(vehicle.systemId, vehicle.componentId, &vehicle.status, &answer, &values);
                    });
                });
            }
            if (message.msgid != MAVLINK_MSG_ID_COMMAND_LONG) {
                continue;
            }
            mavlink_command_long_t command;
            mavlink_msg_command_long_decode(&message, &command);
            const bool question = command.command == MAV_CMD_REQUEST_MESSAGE;
            if (!question) {
                vehicle.sent.push_back(command);
            } else if (command.param1 == float(MAVLINK_MSG_ID_HEARTBEAT)) {
                ++vehicle.asked;
            }
            if (!vehicle.loses || !vehicle.loses(command)) {
                after(vehicle.there, [this, command]() { got(command); });
            }
        }
    }
    void got(const mavlink_command_long_t &command)
    {
        if (command.command == MAV_CMD_REQUEST_MESSAGE) {
            if (vehicle.answersQuestions) {
                after(vehicle.back, [this]() { ack(MAV_CMD_REQUEST_MESSAGE, MAV_RESULT_ACCEPTED); });
            }
            if (command.param1 == float(MAVLINK_MSG_ID_AVAILABLE_MODES)) {
                const int index = int(command.param2);
                vehicle.askedModes.push_back(index);
                if (index >= 1 && size_t(index) <= vehicle.says.size()) {
                    after(vehicle.back, [this, index]() { nameMode(index); });
                }
            }
            if (command.param1 == float(MAVLINK_MSG_ID_HEARTBEAT) && vehicle.beats) {
                after(vehicle.back, [this, state = Vehicle(vehicle)]() mutable { beat(state); });
            }
            return;
        }
        vehicle.got.push_back(command);
        uint8_t result = MAV_RESULT_ACCEPTED;
        if (!vehicle.answers.empty()) {
            result = vehicle.answers.front();
            vehicle.answers.erase(vehicle.answers.begin());
        }
        if (result == MAV_RESULT_ACCEPTED && vehicle.does) {
            if (command.command == kArm) {
                vehicle.armed = command.param1 == 1;
                if (vehicle.armed && vehicle.autopilot == MAV_AUTOPILOT_PX4 && vehicle.mode == kPx4Takeoff) {
                    rises();
                }
            } else if (command.command == MAV_CMD_NAV_TAKEOFF) {
                if (vehicle.autopilot == MAV_AUTOPILOT_PX4) {
                    vehicle.mode = kPx4Takeoff;                 // and takes off with the next arming, whoever arms
                } else if (vehicle.armed && vehicle.mode == 4) {
                    rises();
                }
            } else if (command.command == kMode) {
                vehicle.mode = vehicle.autopilot == MAV_AUTOPILOT_PX4 ? uint32_t(command.param2) << 16 | uint32_t(command.param3) << 24
                                                                      : uint32_t(command.param2);
            }
        }
        if (!vehicle.losesAcks) {
            after(vehicle.back, [this, result, number = command.command]() { ack(number, result); });
        }
    }
    /// In a second
    void rises()
    {
        after(1000ms, [this]() {
            if (vehicle.armed) {
                ++vehicle.flights;
                vehicle.state = MAV_STATE_ACTIVE;
                landed(MAV_LANDED_STATE_TAKEOFF);
            }
        });
    }
    void landed(uint8_t state)
    {
        if (vehicle.autopilot == MAV_AUTOPILOT_PX4) {           // ArduCopter says it only when it is asked to
            speak([&](mavlink_message_t &message) {
                (void) mavlink_msg_extended_sys_state_pack_status(1, 1, &vehicle.status, &message, MAV_VTOL_STATE_UNDEFINED, state);
            });
        }
    }
    void nameMode(int index)
    {
        speak([&](mavlink_message_t &message) {
            mavlink_available_modes_t values{};
            values.number_modes = uint8_t(vehicle.says.size());
            values.mode_index = uint8_t(index);
            values.custom_mode = vehicle.says[size_t(index) - 1].first;
            const std::string &name = vehicle.says[size_t(index) - 1].second;
            std::copy_n(name.data(), std::min(name.size(), sizeof(values.mode_name)), values.mode_name);
            (void) mavlink_msg_available_modes_encode_status(vehicle.systemId, vehicle.componentId, &vehicle.status, &message, &values);
        });
    }
    /// It has come to us
    void ack(uint16_t number, uint8_t result)
    {
        speak([&](mavlink_message_t &message) {
            mavlink_command_ack_t values{};
            values.command = number;
            values.result = result;
            values.target_system = vehicle.station;
            values.target_component = vehicle.stationComponent;
            (void) mavlink_msg_command_ack_encode_status(vehicle.systemId, vehicle.componentId, &vehicle.status, &message, &values);
        });
    }
    void speak(const std::function<void(mavlink_message_t &)> &pack)
    {
        mavlink_message_t message{};
        pack(message);
        if (wire->handler) {
            wire->handler->received(Vehicle::bytes(message));
        }
    }
    int count(uint16_t number) const
    {
        return int(std::ranges::count(vehicle.sent, number, &mavlink_command_long_t::command));
    }
};

inline Order arm()
{
    return {.systemId = 1, .command = kArm, .params = {1}, .isSo = [](const auto &state) { return state.armed; }};
}
inline Order disarm()
{
    return {.systemId = 1, .command = kArm, .params = {0}, .most = 5, .isSo = [](const auto &state) { return !state.armed; },
            .newest = true, .evenIfSilent = true};
}
inline Order mode(uint32_t number, int most = 3)
{
    return {.systemId = 1, .command = kMode, .params = {1, float(number)}, .most = most,
            .isSo = [number](const auto &state) { return state.mode == number; }, .newest = true};
}

} // namespace fake
