#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <deque>
#include <set>
#include <string>

#include "Fake.h"
#include "Params.h"

namespace fake {

/// A vehicle with parameters that answers as ArduCopter 4.7.3 and PX4 1.18.0 do (measured, docs/B8_PARAMS_PLAN_ka.md)
struct ParamVehicle : Vehicle
{
    struct Entry { std::string name; uint8_t type; uint32_t bits; };

    std::vector<Entry> table;
    uint32_t hash = 1000;               ///< PX4
    bool hashIsReal = false;            ///< made of names and values as PX4 does, and not `hash`
    std::set<std::string> notInHash;    ///< volatile
    std::vector<Entry> unused;          ///< PX4 has them, but not in its list: it answers for them without an index, and takes a value
    bool answers = true;
    uint64_t uid = 0;                   ///< of the hardware, in the old field and in the new one
    uint8_t uid2 = 7;
    uint32_t firmware = 0x011200ff;
    std::array<uint8_t, 8> gitHash{};   ///< of the firmware: another build of the same version has another one
    int versions = 0;                   ///< how often it was asked for them
    uint32_t sinceBoot = 60000;         ///< ms
    bool saysTime = true;               ///< since when it is on, when it is asked
    std::map<std::string, uint8_t> refuses;         ///< MAV_PARAM_ERROR
    std::map<std::string, uint32_t> insists;        ///< on this value, whatever is written
    int rubbish = 0;

    // What it was asked for
    int lists = 0;
    std::vector<int> reads;             ///< indexes
    std::vector<std::string> names;     ///< read by name
    std::vector<std::string> sets;      ///< names, in the order in which they came
    int dropped = 0;                    ///< requests for which it had no room

    explicit ParamVehicle(uint8_t which = MAV_AUTOPILOT_ARDUPILOTMEGA, int count = 0)
    {
        autopilot = which;
        for (int i = 0; i < count; ++i) {
            char name[17];
            (void) std::snprintf(name, sizeof(name), "P%04d", i);
            table.push_back({name, MAV_PARAM_TYPE_REAL32, std::bit_cast<uint32_t>(float(i) + 0.5f)});
        }
    }
    bool px4() const { return autopilot == MAV_AUTOPILOT_PX4; }

    void handle(const mavlink_message_t &message)
    {
        if (!answers) {
            return;
        }
        if (message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_LIST && mavlink_msg_param_request_list_get_target_system(&message) == systemId) {
            ++lists;
            _hashFirst = px4() && !_streaming;
            _streaming = true;
            _next = 0;
            _index = 0;
            _counted = uint16_t(table.size());
        }
        if (message.msgid == MAVLINK_MSG_ID_COMMAND_LONG && mavlink_msg_command_long_get_target_system(&message) == systemId
            && mavlink_msg_command_long_get_command(&message) == MAV_CMD_REQUEST_MESSAGE
            && mavlink_msg_command_long_get_param1(&message) == float(MAVLINK_MSG_ID_AUTOPILOT_VERSION)) {
            ++versions;
            _version = true;
        }
        if (message.msgid == MAVLINK_MSG_ID_COMMAND_LONG && mavlink_msg_command_long_get_target_system(&message) == systemId
            && mavlink_msg_command_long_get_command(&message) == MAV_CMD_REQUEST_MESSAGE
            && mavlink_msg_command_long_get_param1(&message) == float(MAVLINK_MSG_ID_SYSTEM_TIME)) {
            _time = saysTime;
        }
        if (message.msgid == MAVLINK_MSG_ID_PARAM_SET && mavlink_msg_param_set_get_target_system(&message) == systemId) {
            _set(message);
        }
        if (message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_READ && mavlink_msg_param_request_read_get_target_system(&message) == systemId) {
            const int index = mavlink_msg_param_request_read_get_param_index(&message);
            char name[17] = {};
            (void) mavlink_msg_param_request_read_get_param_id(&message, name);
            if (index >= 0) {
                reads.push_back(index);
            } else {
                names.push_back(name);
            }
            if (!px4() && _queue.size() >= 20) {
                ++dropped;
            } else {
                _queue.push_back({index, name});
            }
        }
    }

    /// What it sends in 100 ms
    std::vector<mavlink_message_t> step()
    {
        std::vector<mavlink_message_t> out = std::exchange(_confirmed, {});
        sinceBoot += 100;
        if (std::exchange(_time, false)) {
            mavlink_system_time_t values{};
            values.time_boot_ms = sinceBoot;
            mavlink_message_t message{};
            (void) mavlink_msg_system_time_encode(systemId, MAV_COMP_ID_AUTOPILOT1, &message, &values);
            out.push_back(message);
        }
        if (std::exchange(_version, false)) {
            out.push_back(version());
        }
        for (size_t i = 0; !_queue.empty() && i < (px4() ? 1000u : 6u); ++i) {
            const auto [index, name] = _queue.front();
            _queue.pop_front();
            if (index < 0 && px4() && name == "_HASH_CHECK") {
                out.push_back(hashNow());
                continue;
            }
            const auto entry = index >= 0 ? (size_t(index) < table.size() ? table.begin() + index : table.end())
                                          : std::find_if(table.begin(), table.end(), [&](const Entry &one) { return one.name == name; });
            const auto hidden = std::find_if(unused.begin(), unused.end(), [&](const Entry &one) { return index < 0 && one.name == name; });
            if (entry == table.end() && hidden != unused.end()) {
                out.push_back(value(*hidden, 65535, uint16_t(table.size())));
            } else if (entry != table.end()) {
                const uint16_t at = px4() ? uint16_t(entry - table.begin()) : index >= 0 ? uint16_t(index) : uint16_t(65535);
                out.push_back(value(*entry, at, uint16_t(table.size())));
            } else if (index < 0 || px4()) {
                // PX4 leaves the index of an error about a name as it finds it in the memory
                out.push_back(error(name, index < 0 && px4() ? int16_t(rubbish) : int16_t(index), MAV_PARAM_ERROR_DOES_NOT_EXIST));
            }
        }
        if (_streaming && std::exchange(_hashFirst, false)) {
            out.push_back(hashNow());
        }
        for (int i = 0; _streaming && i < 100; ++i) {
            if (_next >= table.size()) {
                _streaming = false;
                break;
            }
            // ArduPilot counts on by itself, and says how many there were when the list began
            out.push_back(value(table[_next], uint16_t(px4() ? int(_next) : _index), px4() ? uint16_t(table.size()) : _counted));
            ++_next;
            ++_index;
        }
        return out;
    }
    mavlink_message_t version()
    {
        mavlink_autopilot_version_t values{};
        values.capabilities = px4() ? MAV_PROTOCOL_CAPABILITY_PARAM_ENCODE_BYTEWISE : MAV_PROTOCOL_CAPABILITY_PARAM_ENCODE_C_CAST;
        values.uid = uid;
        values.uid2[17] = uid2;
        values.flight_sw_version = firmware;
        std::copy(gitHash.begin(), gitHash.end(), values.flight_custom_version);
        mavlink_message_t message{};
        (void) mavlink_msg_autopilot_version_encode(systemId, MAV_COMP_ID_AUTOPILOT1, &message, &values);
        return message;
    }
    /// Whatever it was doing is forgotten. The parameters are kept
    void reboot()
    {
        _confirmed.clear();
        _queue.clear();
        _streaming = _hashFirst = _version = _time = false;
        sinceBoot = 0;
    }
    size_t waiting() const { return _queue.size(); }    ///< requests that it has not answered yet
    size_t reached() const { return _next; }

    /// New ones appear before `at`, as when another one is switched on. The list goes on from the parameter that was next
    void insert(size_t at, const std::vector<Entry> &added)
    {
        table.insert(table.begin() + long(at), added.begin(), added.end());
        if (_next > at) {
            _next += added.size();
        }
    }

    mavlink_message_t value(const Entry &entry, uint16_t index, uint16_t count, uint8_t component = MAV_COMP_ID_AUTOPILOT1)
    {
        mavlink_param_value_t values{};
        std::memcpy(&values.param_value, &entry.bits, 4);
        values.param_type = entry.type;
        values.param_index = index;
        values.param_count = count;
        std::copy_n(entry.name.data(), std::min<size_t>(entry.name.size(), 16), values.param_id);
        mavlink_message_t message{};
        (void) mavlink_msg_param_value_encode_status(systemId, component, &status, &message, &values);
        return message;
    }
    mavlink_message_t hashNow() { return value({"_HASH_CHECK", MAV_PARAM_TYPE_UINT32, hashIsReal ? realHash() : hash}, 65535, uint16_t(table.size())); }
    uint32_t realHash() const
    {
        std::map<std::string, uint32_t> sorted;
        for (const Entry &entry : table) {
            if (!notInHash.contains(entry.name)) {
                sorted[entry.name] = entry.bits;
            }
        }
        uint32_t crc = 0;
        const auto add = [&crc](uint8_t byte) {
            crc ^= byte;
            for (int bit = 0; bit < 8; ++bit) {
                crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320u : 0u);
            }
        };
        for (const auto &[name, bits] : sorted) {
            std::for_each(name.begin(), name.end(), add);
            for (int i = 0; i < 4; ++i) {
                add(uint8_t(bits >> 8 * i));
            }
        }
        return crc;
    }
    mavlink_message_t error(const std::string &name, int16_t index, uint8_t what, uint8_t station = 255)
    {
        mavlink_param_error_t values{};
        values.target_system = station;
        values.target_component = MAV_COMP_ID_MISSIONPLANNER;
        values.param_index = index;
        values.error = what;
        std::copy_n(name.data(), std::min<size_t>(name.size(), 16), values.param_id);
        mavlink_message_t message{};
        (void) mavlink_msg_param_error_encode_status(systemId, componentId, &status, &message, &values);
        return message;
    }

private:
    bool _version = false, _time = false;
    void _set(const mavlink_message_t &message)
    {
        char name[17] = {};
        (void) mavlink_msg_param_set_get_param_id(&message, name);
        const uint8_t setType = mavlink_msg_param_set_get_param_type(&message);
        uint32_t bits = _MAV_RETURN_uint32_t(&message, 0);
        sets.push_back(name);
        const auto entry = std::find_if(table.begin(), table.end(), [&](const Entry &one) { return one.name == name; });
        const auto hidden = std::find_if(unused.begin(), unused.end(), [&](const Entry &one) { return one.name == name; });
        if (entry == table.end() && hidden != unused.end() && !refuses.contains(name) && setType == hidden->type) {
            hidden->bits = insists.contains(name) ? insists.at(name) : bits;
            _confirmed.insert(_confirmed.end(), 2, value(*hidden, 65535, uint16_t(table.size())));     // it stays out of the list
            return;
        }
        if (entry == table.end() || refuses.contains(name) || (px4() && setType != entry->type)) {
            _confirmed.push_back(error(name, px4() ? int16_t(rubbish) : int16_t(-1), entry == table.end() && hidden == unused.end() ? uint8_t(MAV_PARAM_ERROR_DOES_NOT_EXIST)
                                       : refuses.contains(name) ? refuses.at(name) : uint8_t(MAV_PARAM_ERROR_TYPE_MISMATCH)));
            return;
        }
        if (insists.contains(name)) {
            bits = insists.at(name);
        }
        const bool changed = std::exchange(entry->bits, bits) != bits;
        const uint16_t index = px4() ? uint16_t(entry - table.begin()) : uint16_t(65535);
        for (int i = px4() && changed ? 2 : 1; i > 0; --i) {
            _confirmed.push_back(value(*entry, index, uint16_t(table.size())));
        }
    }

    std::vector<mavlink_message_t> _confirmed;
    std::deque<std::pair<int, std::string>> _queue;
    bool _streaming = false, _hashFirst = false;
    size_t _next = 0;
    int _index = 0;
    uint16_t _counted = 0;
};

inline std::string idOf(const mavlink_message_t &message)
{
    char name[17] = {};
    (void) mavlink_msg_param_value_get_param_id(&message, name);
    return name;
}

/// The engine, its parameters, and one vehicle on a link that a test can disturb
struct ParamWorld : World
{
    using State = dh::Params::State;

    std::shared_ptr<Wire> wire;
    int id = 0;
    ParamVehicle vehicle;
    dh::Params params;
    /// How often each message gets through: 0 is lost, 2 comes twice
    std::function<int(const mavlink_message_t &)> toApp = [](const auto &) { return 1; }, toVehicle = [](const auto &) { return 1; };
    std::function<void(std::vector<mavlink_message_t> &)> order;            ///< of what comes in 100 ms
    std::function<void()> meanwhile;                                        ///< every 100 ms, before the vehicle sends
    size_t mostAtOnce = 0;              ///< requests for single ones in 100 ms
    int beat = 0;
    bool beats = true;

    explicit ParamWorld(ParamVehicle made, dh::Params::Config config = {}) : vehicle(std::move(made)), params(engine, config, [this]() { return now; })
    {
        std::tie(wire, id) = link();
        wire->handler->received(vehicle.heartbeat());
    }
    void step()
    {
        now += 100ms;
        size_t asked = 0;
        for (const mavlink_message_t &message : wire->takeSent()) {
            asked += message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_READ;
            for (int i = toVehicle(message); i > 0; --i) {
                vehicle.handle(message);
            }
        }
        mostAtOnce = std::max(mostAtOnce, asked);
        if (meanwhile) {
            meanwhile();
        }
        if (beats && beat++ % 10 == 0) {
            wire->handler->received(vehicle.heartbeat());
        }
        std::vector<mavlink_message_t> coming;
        for (const mavlink_message_t &message : vehicle.step()) {
            coming.insert(coming.end(), size_t(toApp(message)), message);
        }
        if (order) {
            order(coming);
        }
        for (const mavlink_message_t &message : coming) {
            wire->handler->received(Vehicle::bytes(message));
        }
        engine.tick();
        params.tick();
    }
    void run(std::chrono::milliseconds time)
    {
        for (auto passed = 0ms; passed < time; passed += 100ms) {
            step();
        }
    }
    /// Until the list has ended, in one way or the other
    dh::Params::Status load(std::chrono::seconds most = 60s)
    {
        params.load(1);
        for (auto passed = 0ms; passed < most && status().state == State::Loading; passed += 100ms) {
            step();
        }
        return status();
    }
    dh::Params::Status status() const { return params.status(1); }

    /// Exactly the parameters of the vehicle, with their values
    bool right() const
    {
        const auto has = params.list(1);
        return has.size() == vehicle.table.size() && std::all_of(vehicle.table.begin(), vehicle.table.end(), [&](const auto &entry) {
            const auto found = has.find(entry.name.substr(0, 16));
            const auto value = dh::decodeParam(dh::paramEncoding(vehicle.autopilot), entry.type, entry.bits);
            return found != has.end() && value && found->second.type == entry.type && found->second.value.value == value->value;
        });
    }
};

} // namespace fake
