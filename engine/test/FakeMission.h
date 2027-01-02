#pragma once

#include <doctest.h>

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
    bool saysIds = true;                        ///< PX4: false as before opaque_id
    bool answers = true;
    bool saysTime = true;                       ///< answers TIMESYNC
    bool oldForm = false;                       ///< sends MISSION_ITEM, whatever it is asked
    int busy = 0;                               ///< ms: somebody else uploads

    // How it takes an upload
    std::map<std::pair<Part, int>, int> refuses;    ///< item: MAV_MISSION_RESULT
    std::map<Part, size_t> room{{Part::Mission, 650}, {Part::Fence, 70}, {Part::Rally, 46}};
    bool erasesFence = false;                   ///< ArduPilot: accepted, and gone 0.1 s later
    int erasesAfter = 100;                      ///< ms
    bool keepsOld = false;                      ///< it accepts, and has the old plan all the same
    bool changesValues = false;                 ///< as they do: the yaw of a waypoint, the pitch of a takeoff
    std::optional<std::string> uid = "drone";   ///< its number; empty: only zeros; none: it does not answer
    bool saysCurrent = false;                   ///< MISSION_CURRENT every second. ArduPilot: from the moment that it is asked to
    int current = 0;                            ///< item of the mission, as it numbers them
    std::optional<float> restart = 0;           ///< MIS_RESTART
    std::vector<std::pair<Part, int>> counts;   ///< MISSION_COUNT of the station
    std::vector<std::pair<Part, int>> items;    ///< MISSION_ITEM_INT of the station
    std::map<Part, dh::MissionItems> got;       ///< the items of the last upload, as they came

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
        } else if (message.msgid == MAVLINK_MSG_ID_MISSION_COUNT && mavlink_msg_mission_count_get_target_system(&message) == systemId) {
            _takes(Part(mavlink_msg_mission_count_get_mission_type(&message)), mavlink_msg_mission_count_get_count(&message));
        } else if (message.msgid == MAVLINK_MSG_ID_MISSION_ITEM_INT && mavlink_msg_mission_item_int_get_target_system(&message) == systemId) {
            _item(message);
        } else if (message.msgid == MAVLINK_MSG_ID_COMMAND_LONG && mavlink_msg_command_long_get_target_system(&message) == systemId) {
            const int command = mavlink_msg_command_long_get_command(&message), id = int(mavlink_msg_command_long_get_param1(&message));
            if (command == MAV_CMD_REQUEST_MESSAGE && id == MAVLINK_MSG_ID_AUTOPILOT_VERSION && uid) {
                _out.push_back(version());
            } else if (command == MAV_CMD_SET_MESSAGE_INTERVAL && id == MAVLINK_MSG_ID_MISSION_CURRENT) {
                saysCurrent = true;
            }
        } else if (message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_READ && restart) {
            mavlink_param_request_read_t values;
            mavlink_msg_param_request_read_decode(&message, &values);
            if (std::string(values.param_id, strnlen(values.param_id, 16)) == "MIS_RESTART") {
                mavlink_param_value_t value{};
                std::memcpy(value.param_id, "MIS_RESTART", 11);
                value.param_value = *restart;
                value.param_type = MAV_PARAM_TYPE_INT8;
                _out.push_back(_packed(mavlink_msg_param_value_encode_status, value));
            }
        }
    }
    /// It is off and on again: an upload that was open is forgotten, what it had written stays
    void reboots()
    {
        _receiving.reset();
        _sending.reset();
        _out.clear();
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
        if (_receiving) {
            _receiving->silent += 100;
            if (_receiving->silent >= (px4() ? 5500 : 8000)) {
                if (!px4()) {
                    _out.push_back(ack(_receiving->part, MAV_MISSION_OPERATION_CANCELLED));
                }
                _receiving.reset();
            } else if (_receiving->silent % (px4() ? 300 : 1000) == 0) {
                _out.push_back(request(_receiving->part, _receiving->next));
            }
        }
        if (_erase > 0 && (_erase -= 100) == 0) {
            has[Part::Fence].clear();
        }
        if (saysCurrent && (_clock += 100) % 1000 == 0) {
            _out.push_back(missionCurrent());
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
    mavlink_message_t version()
    {
        mavlink_autopilot_version_t values{};
        for (size_t i = 0; i < uid->size(); ++i) {
            values.uid2[i] = uint8_t((*uid)[i]);
        }
        return _packed(mavlink_msg_autopilot_version_encode_status, values);
    }
    mavlink_message_t missionCurrent()
    {
        mavlink_mission_current_t values{};
        values.seq = uint16_t(current);
        values.total = uint16_t(has[Part::Mission].size() - (px4() || has[Part::Mission].empty() ? 0 : 1));
        values.mission_id = saysIds ? ids[Part::Mission] : 0;
        values.fence_id = saysIds ? ids[Part::Fence] : 0;
        values.rally_points_id = saysIds ? ids[Part::Rally] : 0;
        return _packed(mavlink_msg_mission_current_encode_status, values);
    }
    mavlink_message_t request(Part part, int seq)
    {
        if (px4()) {
            mavlink_mission_request_int_t values{};
            values.seq = uint16_t(seq);
            values.mission_type = uint8_t(part);
            _to(values);
            return _packed(mavlink_msg_mission_request_int_encode_status, values);
        }
        mavlink_mission_request_t values{};         // the older one, and takes a MISSION_ITEM_INT
        values.seq = uint16_t(seq);
        values.mission_type = uint8_t(part);
        _to(values);
        return _packed(mavlink_msg_mission_request_encode_status, values);
    }
    mavlink_message_t accepted(Part part, uint32_t id)
    {
        mavlink_mission_ack_t values{};
        values.mission_type = uint8_t(part);
        values.opaque_id = saysIds ? id : 0;
        _to(values);
        return _packed(mavlink_msg_mission_ack_encode_status, values);
    }
    mavlink_message_t count(Part part, std::optional<int> other = {})
    {
        mavlink_mission_count_t values{};
        values.count = uint16_t(other.value_or(int(has[part].size())));
        values.mission_type = uint8_t(part);
        values.opaque_id = saysIds ? ids[part] : 0;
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
        values.param1 = one.params[0];          // packed: GCC binds no reference to them
        values.param2 = one.params[1];
        values.param3 = one.params[2];
        values.param4 = one.params[3];
        values.x = one.x;
        values.y = one.y;
        values.z = one.z;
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
    struct Receiving
    {
        Part part;
        int count = 0, next = 0, silent = 0;
        dh::MissionItems items;
    };
    /// MISSION_COUNT: somebody uploads
    void _takes(Part part, int size)
    {
        counts.emplace_back(part, size);
        if (px4() && _receiving) {
            _out.push_back(_receiving->part == part && _receiving->next == 0 ? request(part, 0) : ack(_receiving->part, MAV_MISSION_ERROR));
        } else if (px4() && _sending) {
            _out.push_back(ack(*_sending, MAV_MISSION_ERROR));
        } else if (busy > 0) {
            _out.push_back(ack(part, px4() ? MAV_MISSION_ERROR : MAV_MISSION_DENIED));
        } else if (size_t(size) > room[part]) {
            _out.push_back(ack(part, MAV_MISSION_NO_SPACE));
        } else {
            got[part].clear();
            _receiving = Receiving{part, size, 0, 0, {}};
            if (_inPlace(part) && has[part].size() > size_t(size)) {
                has[part].resize(size_t(size));
            }
            if (size == 0) {
                _taken();
            } else {
                _out.push_back(request(part, 0));
            }
        }
    }
    /// ArduPilot writes a mission and rally points over the old ones, item by item
    bool _inPlace(Part part) const { return !px4() && part != Part::Fence && !keepsOld; }
    void _item(const mavlink_message_t &message)
    {
        mavlink_mission_item_int_t values;
        mavlink_msg_mission_item_int_decode(&message, &values);
        const Part part = Part(values.mission_type);
        items.emplace_back(part, values.seq);
        if (!_receiving) {
            _out.push_back(px4() && _last == std::pair(part, int(values.seq)) ? accepted(part, ids[part]) : ack(part, MAV_MISSION_ERROR));
            return;
        }
        if (_receiving->part != part || values.seq != _receiving->next) {
            if (!px4()) {
                _out.push_back(ack(part, MAV_MISSION_INVALID_SEQUENCE));
            }
            return;
        }
        if (const auto refused = refuses.find({part, int(values.seq)}); refused != refuses.end()) {
            _out.push_back(ack(part, uint8_t(refused->second)));
            _receiving.reset();
            return;
        }
        dh::MissionItem item{values.command, values.frame, values.autocontinue, {values.param1, values.param2, values.param3, values.param4},
                             values.x, values.y, values.z};
        got[part].push_back(item);
        if (px4()) {
            item.frame = item.frame == MAV_FRAME_GLOBAL ? uint8_t(MAV_FRAME_GLOBAL_INT)
                : item.frame == MAV_FRAME_GLOBAL_RELATIVE_ALT ? uint8_t(MAV_FRAME_GLOBAL_RELATIVE_ALT_INT) : item.frame;
            if (changesValues && item.command == MAV_CMD_NAV_TAKEOFF) {
                item.params[0] = 0;
            }
        } else {
            item.frame = item.frame == MAV_FRAME_GLOBAL_INT || item.frame == MAV_FRAME_MISSION ? uint8_t(MAV_FRAME_GLOBAL)
                : item.frame == MAV_FRAME_GLOBAL_RELATIVE_ALT_INT ? uint8_t(MAV_FRAME_GLOBAL_RELATIVE_ALT) : item.frame;
            if (changesValues && item.command == MAV_CMD_NAV_WAYPOINT) {
                item.params[3] = 0;
            }
        }
        if (_inPlace(part)) {
            dh::MissionItems &old = has[part];
            if (old.size() <= size_t(values.seq)) {
                old.push_back(item);
            } else if (part != Part::Mission || values.seq > 0) {       // it keeps its own home position
                old[values.seq] = item;
            }
        }
        _receiving->items.push_back(item);
        _receiving->silent = 0;
        if (++_receiving->next == _receiving->count) {
            _taken();
        } else {
            _out.push_back(request(part, _receiving->next));
        }
    }
    /// All of them are there
    void _taken()
    {
        const Part part = _receiving->part;
        if (!keepsOld) {
            if (!_inPlace(part)) {
                has[part] = _receiving->items;
                if (part != Part::Mission) {                // neither of the two keeps it there, except PX4 in a rally point
                    for (dh::MissionItem &one : has[part]) {
                        one.autocontinue = px4() && part == Part::Rally ? one.autocontinue : 0;
                    }
                }
            }
            if (px4()) {
                ids[part] = dh::missionId(got[part]);
            }
        }
        _last = std::pair(part, _receiving->count - 1);
        _erase = erasesFence && part == Part::Fence ? erasesAfter : 0;
        _receiving.reset();
        _out.push_back(accepted(part, px4() ? ids[part] : 0));
    }
    void _list(Part part)
    {
        lists.push_back(part);
        if (_receiving && (px4() || _receiving->part == part)) {
            _out.push_back(ack(_receiving->part, px4() ? MAV_MISSION_ERROR : MAV_MISSION_DENIED));
        } else if (!px4()) {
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
    std::optional<Receiving> _receiving;
    std::pair<Part, int> _last{Part::Mission, -1};      ///< the last item of the last upload
    int _erase = 0;                     ///< ms until the fence is gone
    int _clock = 0;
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

inline bool same(const dh::MissionPlan &a, const dh::MissionPlan &b)
{
    return std::all_of(std::begin(kParts), std::end(kParts), [&](Part part) { return same(a[part], b[part]); });
}

/// Marks that outlive a Missions, as the ones on a disk do
struct Store : dh::MissionMarkStore
{
    std::map<std::string, dh::MissionMarks> kept;
    std::string wrong;                          ///< nothing can be written
    std::string fails;                          ///< save() says this
    int saves = 0;
    std::function<void(const dh::MissionMarks &)> saved;

    std::string problem() const override { return wrong; }
    std::optional<dh::MissionMarks> load(const std::string &uid) override
    {
        const auto found = kept.find(uid);
        return found == kept.end() ? std::nullopt : std::optional(found->second);
    }
    std::string save(const std::string &uid, const dh::MissionMarks &marks) override
    {
        if (!fails.empty()) {
            return fails;
        }
        ++saves;
        kept[uid] = marks;
        if (saved) {
            saved(marks);
        }
        return {};
    }
    /// Of the only vehicle that it knows
    dh::MissionMark mark(Part part = Part::Mission) const { return kept.empty() ? dh::MissionMark() : kept.begin()->second[size_t(part)]; }
};

/// The engine, its missions, and one vehicle on a link that a test can disturb
struct MissionWorld : World
{
    using State = dh::Missions::State;
    using Time = dh::Engine::Time;

    std::shared_ptr<Wire> wire;
    int id = 0;
    MissionVehicle vehicle;
    dh::RoundTrip roundTrip{engine, [this]() { return now; }};
    dh::Missions missions;
    /// How often each message gets through: 0 is lost, 2 comes twice
    std::function<int(const mavlink_message_t &)> toApp = [](const auto &) { return 1; }, toVehicle = [](const auto &) { return 1; };
    std::function<void(std::vector<mavlink_message_t> &)> order;            ///< of what comes in 100 ms
    std::function<void()> meanwhile;                                        ///< every 100 ms, before the vehicle sends
    std::chrono::milliseconds each{0};                                      ///< on the way, in each direction
    std::vector<std::pair<Time, mavlink_message_t>> asked;                  ///< everything but heartbeats, when it was sent
    std::multimap<Time, mavlink_message_t> there, back;
    int beat = 0;
    bool beats = true;
    bool secondSpeaks = false;                  ///< `second`, with the same id, is heard too: at another address of the link
    bool firstSpeaks = true;
    MissionVehicle second{MAV_AUTOPILOT_ARDUPILOTMEGA, 5, 0, 0};

    using Uploaded = dh::Missions::Uploaded;
    using Warning = dh::Missions::Warning;

    explicit MissionWorld(MissionVehicle made, dh::MissionMarkStore *store = nullptr)
        : vehicle(std::move(made)), missions(engine, roundTrip, [this]() { return now; }, store)
    {
        std::tie(wire, id) = link();
        wire->many = true;
        wire->handler->received(vehicle.heartbeat(), 1);
    }
    void step()
    {
        for (const mavlink_message_t &message : wire->takeSent(1)) {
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
        const bool full = (beats || secondSpeaks) && beat++ % 10 == 0;
        if (beats && firstSpeaks && full) {
            wire->handler->received(vehicle.heartbeat(), 1);
        }
        for (const mavlink_message_t &message : wire->takeSent(2)) {
            if (message.msgid != MAVLINK_MSG_ID_HEARTBEAT) {
                asked.emplace_back(now, message);
            }
            second.handle(message);
        }
        for (const mavlink_message_t &message : second.step()) {
            if (secondSpeaks) {
                wire->handler->received(Vehicle::bytes(message), 2);
            }
        }
        if (secondSpeaks && full) {
            wire->handler->received(second.heartbeat(), 2);
        }
        for (const mavlink_message_t &message : firstSpeaks ? vehicle.step() : std::vector<mavlink_message_t>()) {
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
            wire->handler->received(Vehicle::bytes(message), 1);
        }
        engine.tick();
        roundTrip.tick();
        missions.tick();
        for (const Part part : kParts) {        // whatever fails says why, to people and to programs
            const auto has = status(part);
            CHECK(has.why.empty() == (has.cause.reason == dh::Missions::Cause::Reason::None));
        }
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
    using Loaded = dh::Missions::Loaded;
    /// Only these, until it has an answer. Empty: it never had one
    std::vector<Loaded> load(const std::vector<Part> &parts, std::chrono::seconds most = 300s)
    {
        const auto answer = std::make_shared<std::optional<std::vector<Loaded>>>();
        missions.load(1, parts, [answer](const auto &all) { *answer = all; });
        for (auto passed = 0ms; passed < most && !*answer; passed += 100ms) {
            step();
        }
        const auto result = answer->value_or(std::vector<Loaded>{});
        run(100ms + each);
        return result;
    }
    dh::Missions::Status status(Part part = Part::Mission) const { return missions.status(1, part); }

    static dh::MissionItem home() { return {MAV_CMD_NAV_WAYPOINT, MAV_FRAME_GLOBAL, 1, {}, 426600000, 446400000, 1750}; }
    static void explained(const std::vector<Uploaded> &all)
    {
        for (const Uploaded &one : all) {
            CHECK(one.why.empty() == (one.cause.reason == dh::Missions::Cause::Reason::None));
        }
    }
    /// Until it has an answer. Empty: it never had one
    std::vector<Uploaded> upload(const dh::MissionPlan &plan, std::chrono::seconds most = 600s)
    {
        std::optional<std::vector<Uploaded>> answer;
        missions.upload(1, plan, home(), [&answer](const auto &all) { answer = all; });
        for (auto passed = 0ms; passed < most && !answer; passed += 100ms) {
            step();
        }
        const auto result = answer.value_or(std::vector<Uploaded>{});
        explained(result);
        run(100ms + each);
        return result;
    }
    /// Only these
    std::vector<Uploaded> upload(const dh::MissionPlan &plan, const std::vector<Part> &parts, std::chrono::seconds most = 600s)
    {
        std::optional<std::vector<Uploaded>> answer;
        missions.upload(1, plan, home(), parts, [&answer](const auto &all) { answer = all; });
        for (auto passed = 0ms; passed < most && !answer; passed += 100ms) {
            step();
        }
        const auto result = answer.value_or(std::vector<Uploaded>{});
        explained(result);
        run(100ms + each);
        return result;
    }
    dh::Missions::Checked check(std::chrono::seconds most = 120s)
    {
        std::optional<dh::Missions::Checked> answer;
        missions.checkBeforeArm(1, [&answer](const auto &one) { answer = one; });
        for (auto passed = 0ms; passed < most && !answer; passed += 100ms) {
            step();
        }
        const auto result = answer.value_or(dh::Missions::Checked{false, "no answer"});
        CHECK(result.ok == (answer && result.why.empty() && result.causes.empty()));
        return result;
    }
    /// Which warning there is about a part; of the whole plan: without one
    bool warns(Warning::Kind kind, std::optional<Part> part) const
    {
        const auto all = missions.warnings(1);
        return std::any_of(all.begin(), all.end(), [&](const Warning &one) { return one.kind == kind && one.part == part && !one.text.empty(); });
    }
    /// The vehicle, as the user counts
    bool vehicleHas(const dh::MissionPlan &plan) const
    {
        return std::all_of(std::begin(kParts), std::end(kParts), [&](Part part) {
            dh::MissionItems all = part == Part::Mission ? dh::missionFromVehicle(vehicle.autopilot, vehicle.has.at(part)) : vehicle.has.at(part);
            return dh::compareMission(vehicle.autopilot, part, plan[part], all).other.empty();
        });
    }
    /// It is off for so long
    void off(std::chrono::milliseconds time)
    {
        beats = firstSpeaks = vehicle.answers = false;
        run(time);
        beats = firstSpeaks = vehicle.answers = true;
    }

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
