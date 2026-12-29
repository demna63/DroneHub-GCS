#pragma once

#include <cstring>
#include <map>
#include <string>
#include <utility>

#include "Fake.h"
#include "Missions.h"

namespace fake {

using Part = dh::MissionPart;
constexpr Part kParts[] = {Part::Mission, Part::Fence, Part::Rally};

inline dh::MissionItem waypoint(int n, float altitude = 30)
{
    return {MAV_CMD_NAV_WAYPOINT, MAV_FRAME_GLOBAL_RELATIVE_ALT_INT, 1, {}, 426600000 + 1000 * n, 446400000 + 1000 * n, altitude};
}
inline dh::MissionItems waypoints(int count, float altitude = 30)
{
    dh::MissionItems items;
    for (int i = 0; i < count; ++i) {
        items.push_back(waypoint(i, altitude));
    }
    return items;
}
inline dh::MissionItems polygon(int count)
{
    dh::MissionItems items;
    for (int i = 0; i < count; ++i) {
        items.push_back({MAV_CMD_NAV_FENCE_POLYGON_VERTEX_INCLUSION, MAV_FRAME_GLOBAL, 1, {float(count)}, 426600000 + 1000 * i * i, 446400000 + 1000 * i, 0});
    }
    return items;
}
inline dh::MissionItems rallyPoints(int count)
{
    dh::MissionItems items;
    for (int i = 0; i < count; ++i) {
        items.push_back({MAV_CMD_NAV_RALLY_POINT, MAV_FRAME_GLOBAL_RELATIVE_ALT, 1, {}, 426600000 + 5000 * i, 446400000, 40});
    }
    return items;
}

/// As it is after its way over a link. Zeros at the end are cut off when it is packed, and the checksum stands there: who looks
/// at a field would read that
inline mavlink_message_t whole(mavlink_message_t message)
{
    std::memset(_MAV_PAYLOAD_NON_CONST(&message) + message.len, 0, MAVLINK_MAX_PAYLOAD_LEN - message.len);
    return message;
}

/// A vehicle whose plan is read. It answers as ArduCopter 4.7.3 and PX4 1.18.0 do (measured, docs/B9_MISSION_PLAN_ka.md)
struct MissionVehicle : Vehicle
{
    std::map<Part, dh::MissionItems> has;       ///< as it numbers them: of ArduPilot with the home position
    std::map<Part, uint32_t> ids;               ///< PX4
    bool answers = true;
    bool saysTime = true;                       ///< answers TIMESYNC
    bool oldForm = false;                       ///< sends MISSION_ITEM, whatever it is asked
    int busy = 0;                               ///< ms: somebody else uploads

    // What it was asked for
    std::vector<Part> lists;
    std::vector<std::pair<Part, int>> reads;
    std::vector<std::pair<Part, int>> acks;     ///< with the MAV_MISSION_RESULT
    int brokenOff = 0;                          ///< PX4, because of a wrong number
    int questions = 0;                          ///< TIMESYNC

    explicit MissionVehicle(uint8_t which = MAV_AUTOPILOT_ARDUPILOTMEGA, int mission = 0, int fence = 0, int rally = 0)
    {
        autopilot = which;
        has[Part::Mission] = waypoints(mission);
        if (!px4()) {
            has[Part::Mission].insert(has[Part::Mission].begin(), {MAV_CMD_NAV_WAYPOINT, MAV_FRAME_GLOBAL, 1, {}, 426600000, 446400000, 1750});
        }
        has[Part::Fence] = polygon(fence);
        has[Part::Rally] = rallyPoints(rally);
        if (px4()) {
            ids = {{Part::Mission, 1001}, {Part::Fence, 1002}, {Part::Rally, 1003}};
        }
    }
    bool px4() const { return autopilot == MAV_AUTOPILOT_PX4; }

    void handle(const mavlink_message_t &message)
    {
        if (!answers) {
            return;
        }
        if (message.msgid == MAVLINK_MSG_ID_TIMESYNC && mavlink_msg_timesync_get_tc1(&message) == 0) {
            ++questions;
            if (saysTime) {
                _out.push_back(time(mavlink_msg_timesync_get_ts1(&message)));
            }
        } else if (message.msgid == MAVLINK_MSG_ID_MISSION_REQUEST_LIST && mavlink_msg_mission_request_list_get_target_system(&message) == systemId) {
            _list(Part(mavlink_msg_mission_request_list_get_mission_type(&message)));
        } else if (message.msgid == MAVLINK_MSG_ID_MISSION_REQUEST_INT && mavlink_msg_mission_request_int_get_target_system(&message) == systemId) {
            _read(Part(mavlink_msg_mission_request_int_get_mission_type(&message)), mavlink_msg_mission_request_int_get_seq(&message));
        } else if (message.msgid == MAVLINK_MSG_ID_MISSION_ACK && mavlink_msg_mission_ack_get_target_system(&message) == systemId) {
            const auto part = Part(mavlink_msg_mission_ack_get_mission_type(&message));
            acks.emplace_back(part, mavlink_msg_mission_ack_get_type(&message));
            if (_sending == part) {
                _sending.reset();
            }
        }
    }
    /// What it sends in 100 ms
    std::vector<mavlink_message_t> step()
    {
        busy = std::max(0, busy - 100);
        _silent += 100;
        if (_sending && _silent > 5000) {
            _sending.reset();                   // without a word to us
        } else if (_sending && _next == 0 && _silent % 300 == 0) {
            _out.push_back(count(*_sending));   // PX4 says it again until the first question
        }
        return std::exchange(_out, {});
    }

    mavlink_message_t time(int64_t question, uint8_t station = 255)
    {
        mavlink_timesync_t values{};
        values.tc1 = 77;
        values.ts1 = question;
        values.target_system = station;
        values.target_component = MAV_COMP_ID_MISSIONPLANNER;
        return _packed(mavlink_msg_timesync_encode_status, values);
    }
    mavlink_message_t count(Part part, std::optional<int> other = {})
    {
        mavlink_mission_count_t values{};
        values.count = uint16_t(other.value_or(int(has[part].size())));
        values.mission_type = uint8_t(part);
        values.opaque_id = ids[part];
        _to(values);
        return _packed(mavlink_msg_mission_count_encode_status, values);
    }
    mavlink_message_t ack(Part part, uint8_t result, uint8_t station = 255)
    {
        mavlink_mission_ack_t values{};
        values.type = result;
        values.mission_type = uint8_t(part);
        _to(values);
        values.target_system = station;
        return _packed(mavlink_msg_mission_ack_encode_status, values);
    }
    mavlink_message_t item(Part part, int seq, uint8_t station = 255)
    {
        const dh::MissionItem &one = has[part].at(size_t(seq));
        mavlink_mission_item_int_t values{};
        values.command = one.command;
        values.frame = one.frame;
        values.autocontinue = one.autocontinue;
        std::tie(values.param1, values.param2, values.param3, values.param4) = std::tie(one.params[0], one.params[1], one.params[2], one.params[3]);
        std::tie(values.x, values.y, values.z) = std::tie(one.x, one.y, one.z);
        values.seq = uint16_t(seq);
        values.mission_type = uint8_t(part);
        _to(values);
        values.target_system = station;
        return _packed(mavlink_msg_mission_item_int_encode_status, values);
    }
    mavlink_message_t oldItem(Part part, int seq)
    {
        const dh::MissionItem &one = has[part].at(size_t(seq));
        mavlink_mission_item_t values{};
        values.command = one.command;
        values.frame = one.frame;
        values.x = float(one.x) / 1e7f;
        values.y = float(one.y) / 1e7f;
        values.z = one.z;
        values.seq = uint16_t(seq);
        values.mission_type = uint8_t(part);
        _to(values);
        return _packed(mavlink_msg_mission_item_encode_status, values);
    }

private:
    template <typename Values>
    static void _to(Values &values)
    {
        values.target_system = 255;
        values.target_component = MAV_COMP_ID_MISSIONPLANNER;
    }
    template <typename Encode, typename Values>
    mavlink_message_t _packed(Encode encode, const Values &values)
    {
        mavlink_message_t message{};
        (void) encode(systemId, componentId, &status, &message, &values);
        return whole(message);
    }
    void _list(Part part)
    {
        lists.push_back(part);
        if (!px4()) {
            _out.push_back(busy > 0 ? ack(part, MAV_MISSION_DENIED) : count(part));
        } else if (busy > 0) {                  // only a text
        } else if (_sending && *_sending != part && _next < int(has[*_sending].size())) {
            _out.push_back(ack(*_sending, MAV_MISSION_ERROR));
        } else {
            _sending = part;
            _next = _silent = 0;
            _out.push_back(count(part));
        }
    }
    void _read(Part part, int seq)
    {
        reads.emplace_back(part, seq);
        const int size = int(has[part].size());
        if (px4()) {
            if (_sending != part) {
                return;
            }
            _silent = 0;
            if ((seq != _next && seq != _next - 1) || seq >= size) {
                ++brokenOff;
                _sending.reset();
                _out.push_back(ack(part, MAV_MISSION_ERROR));
                return;
            }
            _next = seq + 1;
        } else if (busy > 0) {
            _out.push_back(ack(part, MAV_MISSION_DENIED));
            return;
        } else if (seq >= size) {
            _out.push_back(count(part));
            _out.push_back(ack(part, MAV_MISSION_INVALID_SEQUENCE));
            return;
        }
        _out.push_back(oldForm ? oldItem(part, seq) : item(part, seq));
    }

    std::vector<mavlink_message_t> _out;
    std::optional<Part> _sending;       ///< PX4
    int _next = 0;
    int _silent = 0;
};

inline bool same(const dh::MissionItem &a, const dh::MissionItem &b)
{
    return std::tie(a.command, a.frame, a.autocontinue, a.params, a.x, a.y, a.z) == std::tie(b.command, b.frame, b.autocontinue, b.params, b.x, b.y, b.z);
}
inline bool same(const dh::MissionItems &a, const dh::MissionItems &b)
{
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const auto &one, const auto &other) { return same(one, other); });
}

/// The engine, its missions, and one vehicle on a link that a test can disturb
struct MissionWorld : World
{
    using State = dh::Missions::State;
    using Time = dh::Engine::Time;

    std::shared_ptr<Wire> wire;
    int id = 0;
    MissionVehicle vehicle;
    dh::RoundTrip roundTrip{engine, [this]() { return now; }};
    dh::Missions missions{engine, roundTrip, [this]() { return now; }};
    /// How often each message gets through: 0 is lost, 2 comes twice
    std::function<int(const mavlink_message_t &)> toApp = [](const auto &) { return 1; }, toVehicle = [](const auto &) { return 1; };
    std::function<void(std::vector<mavlink_message_t> &)> order;            ///< of what comes in 100 ms
    std::function<void()> meanwhile;                                        ///< every 100 ms, before the vehicle sends
    std::chrono::milliseconds each{0};                                      ///< on the way, in each direction
    std::vector<std::pair<Time, mavlink_message_t>> asked;                  ///< everything but heartbeats, when it was sent
    std::multimap<Time, mavlink_message_t> there, back;
    int beat = 0;
    bool beats = true;

    explicit MissionWorld(MissionVehicle made) : vehicle(std::move(made))
    {
        std::tie(wire, id) = link();
        wire->handler->received(vehicle.heartbeat());
    }
    void step()
    {
        for (const mavlink_message_t &message : wire->takeSent()) {
            if (message.msgid != MAVLINK_MSG_ID_HEARTBEAT) {
                asked.emplace_back(now, message);
            }
            for (int i = toVehicle(message); i > 0; --i) {
                there.emplace(now + each, message);
            }
        }
        now += 100ms;
        for (; !there.empty() && there.begin()->first < now; there.erase(there.begin())) {
            vehicle.handle(there.begin()->second);
        }
        if (meanwhile) {
            meanwhile();
        }
        if (beats && beat++ % 10 == 0) {
            wire->handler->received(vehicle.heartbeat());
        }
        for (const mavlink_message_t &message : vehicle.step()) {
            for (int i = toApp(message); i > 0; --i) {
                back.emplace(now + each, message);
            }
        }
        std::vector<mavlink_message_t> coming;
        for (; !back.empty() && back.begin()->first <= now; back.erase(back.begin())) {
            coming.push_back(back.begin()->second);
        }
        if (order) {
            order(coming);
        }
        for (const mavlink_message_t &message : coming) {
            wire->handler->received(Vehicle::bytes(message));
        }
        engine.tick();
        roundTrip.tick();
        missions.tick();
    }
    void run(std::chrono::milliseconds time)
    {
        for (auto passed = 0ms; passed < time; passed += 100ms) {
            step();
        }
    }
    bool loading() const
    {
        return std::any_of(std::begin(kParts), std::end(kParts), [this](Part part) { return status(part).state == State::Loading; });
    }
    /// Until all three have ended, in one way or the other, and the vehicle has heard of it
    void load(std::chrono::seconds most = 300s)
    {
        missions.load(1);
        for (auto passed = 0ms; passed < most && loading(); passed += 100ms) {
            step();
        }
        run(100ms + each);
    }
    dh::Missions::Status status(Part part = Part::Mission) const { return missions.status(1, part); }

    /// Exactly what the vehicle has, as the user counts
    bool right(Part part = Part::Mission) const
    {
        dh::MissionItems wanted = vehicle.has.at(part);
        if (part == Part::Mission && !vehicle.px4() && !wanted.empty()) {
            wanted.erase(wanted.begin());
        }
        return status(part).state == State::Complete && status(part).count == int(wanted.size()) && same(missions.plan(1)[part], wanted);
    }
    bool allRight() const { return right(Part::Mission) && right(Part::Fence) && right(Part::Rally); }
    /// When the requests of this kind were sent, in ms from the first one
    std::vector<int> times(uint32_t message) const
    {
        std::vector<int> all;
        std::optional<Time> first;
        for (const auto &[at, one] : asked) {
            if (one.msgid == message) {
                first = first.value_or(at);
                all.push_back(int(std::chrono::duration_cast<std::chrono::milliseconds>(at - *first).count()));
            }
        }
        return all;
    }
};

} // namespace fake
