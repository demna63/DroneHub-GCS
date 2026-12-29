#include "Missions.h"

#include <algorithm>
#include <deque>

#include "Request.h"

namespace dh {

namespace {

const char *resultText(uint8_t result)
{
    switch (result) {
    case MAV_MISSION_ERROR: return "ERROR";
    case MAV_MISSION_UNSUPPORTED_FRAME: return "UNSUPPORTED_FRAME";
    case MAV_MISSION_UNSUPPORTED: return "UNSUPPORTED";
    case MAV_MISSION_NO_SPACE: return "NO_SPACE";
    case MAV_MISSION_INVALID: return "INVALID";
    case MAV_MISSION_INVALID_SEQUENCE: return "INVALID_SEQUENCE";
    case MAV_MISSION_DENIED: return "DENIED";
    case MAV_MISSION_OPERATION_CANCELLED: return "OPERATION_CANCELLED";
    default: return "another error";
    }
}

template <typename Values>
void toAutopilot(Values &values, uint8_t systemId, MissionPart part)
{
    values.target_system = systemId;
    values.target_component = MAV_COMP_ID_AUTOPILOT1;
    values.mission_type = uint8_t(part);
}

} // namespace

struct Missions::Table
{
    /// Trip: the round trip is measured first. List: how many items are there. Items: one by one. Again: it begins again
    /// after a pause
    enum class Phase { Idle, Trip, List, Items, Again };
    struct Read
    {
        Status status;
        MissionItems items;                 ///< as the user counts, from the last time that it was complete
    };

    Read &of(Part part) { return parts[size_t(part)]; }
    const Read &of(Part part) const { return parts[size_t(part)]; }

    std::array<Read, kMissionParts.size()> parts;
    std::optional<MissionItem> home;

    // The load() that is going on
    std::deque<Part> toRead;                ///< the first one is being read
    Phase phase = Phase::Idle;
    Time since;                             ///< of the phase
    std::chrono::milliseconds pause{0};     ///< of Again
    Request request;
    std::optional<uint8_t> refusal;         ///< MAV_MISSION_RESULT, instead of the number of items
    int count = 0;
    uint32_t id = 0;
    MissionItems fresh;                     ///< as the vehicle counts
    std::optional<Time> brokenOff;          ///< it has said so, but the item may come all the same: then that was about something older
    int brokenOffAt = -1;                   ///< the item at which it was broken off the last time
    int restarts = 0;
    bool oldForm = false;                   ///< the item has come as a MISSION_ITEM

    void enters(Phase next, Time now)
    {
        phase = next;
        since = now;
        request = {};
        refusal.reset();
        brokenOff.reset();
        oldForm = false;
    }
    void beginsAgain(Time now, std::chrono::milliseconds after)
    {
        ++restarts;
        enters(Phase::Again, now);
        pause = after;
    }
    void beginsPart(Time now)
    {
        restarts = 0;
        brokenOffAt = -1;
        enters(Phase::List, now);
    }
};

Missions::Missions(Engine &engine, RoundTrip &roundTrip, std::function<Time()> now, MissionMarkStore *store)
    : Missions(engine, roundTrip, Config(), std::move(now), store) {}

Missions::Missions(Engine &engine, RoundTrip &roundTrip, Config config, std::function<Time()> now, MissionMarkStore *store)
    : _engine(engine), _roundTrip(roundTrip), _config(config), _now(std::move(now)), _store(store)
{
    for (const uint32_t id : {uint32_t(MAVLINK_MSG_ID_MISSION_COUNT), uint32_t(MAVLINK_MSG_ID_MISSION_ITEM_INT), uint32_t(MAVLINK_MSG_ID_MISSION_ITEM),
                              uint32_t(MAVLINK_MSG_ID_MISSION_ACK)}) {
        _listeners.push_back(_engine.listen({.componentId = MAV_COMP_ID_AUTOPILOT1, .messageId = id, .certain = true},
                                            [this](const mavlink_message_t &message, Engine::LinkId) { _received(message); }));
    }
}

Missions::~Missions()
{
    for (const int listener : _listeners) {
        _engine.unlisten(listener);
    }
}

void Missions::load(uint8_t systemId)
{
    auto &table = _tables[systemId];
    if (!table) {
        table = std::make_unique<Table>();
    }
    if (table->phase == Table::Phase::Idle) {
        _roundTrip.begin(systemId);
    }
    table->toRead.assign(kMissionParts.begin(), kMissionParts.end());
    for (const Part part : kMissionParts) {
        table->of(part).status = {};
        table->of(part).status.state = State::Loading;
    }
    table->beginsPart(_now());
    table->enters(Table::Phase::Trip, _now());
}

Missions::Status Missions::status(uint8_t systemId, Part part) const
{
    const auto found = _tables.find(systemId);
    return found == _tables.end() ? Status() : found->second->of(part).status;
}

MissionPlan Missions::plan(uint8_t systemId) const
{
    MissionPlan plan;
    if (const auto found = _tables.find(systemId); found != _tables.end()) {
        for (const Part part : kMissionParts) {
            plan[part] = found->second->of(part).items;
        }
    }
    return plan;
}

std::optional<MissionItem> Missions::home(uint8_t systemId) const
{
    const auto found = _tables.find(systemId);
    return found == _tables.end() ? std::nullopt : found->second->home;
}

std::vector<Missions::Warning> Missions::warnings(uint8_t systemId) const
{
    std::vector<Warning> warnings;
    if (const auto found = _tables.find(systemId); found != _tables.end()) {
        for (const Part part : kMissionParts) {
            std::string foreign;
            const MissionItems &items = found->second->of(part).items;
            for (size_t i = 0; i < items.size(); ++i) {
                if (!missionPartHas(part, items[i].command)) {
                    foreign += (foreign.empty() ? "#" : ", #") + std::to_string(i + 1) + " (command " + std::to_string(items[i].command) + ")";
                }
            }
            if (!foreign.empty()) {
                warnings.push_back({Warning::Kind::ForeignItems, part, std::string("the ") + missionPartName(part)
                                    + " in the vehicle has items that do not belong there: " + foreign});
            }
        }
    }
    if (_roundTrip.slow(systemId)) {
        warnings.push_back({Warning::Kind::SlowLink, {}, "the link is very slow: a plan may not get through"});
    }
    return warnings;
}

void Missions::_received(const mavlink_message_t &message)
{
    const auto found = _tables.find(message.sysid);
    if (found == _tables.end() || found->second->toRead.empty()) {
        return;
    }
    Table &table = *found->second;
    using Phase = Table::Phase;
    const uint8_t part = uint8_t(table.toRead.front());
    const Engine::Config &us = _engine.config();
    const auto toUs = [&us](const auto &values) { return values.target_system == us.systemId && values.target_component == us.componentId; };
    const int next = int(table.fresh.size());

    if (message.msgid == MAVLINK_MSG_ID_MISSION_COUNT) {
        mavlink_mission_count_t values;
        mavlink_msg_mission_count_decode(&message, &values);
        if (!toUs(values) || values.mission_type != part) {
            return;
        }
        if (table.phase == Phase::Items && (values.count != table.count || values.opaque_id != table.id)) {
            // The plan is another one now. What is still on its way from before must not be taken for the new one
            table.brokenOffAt = -1;
            table.beginsAgain(_now(), _roundTrip.wait(message.sysid));
        } else if (table.phase == Phase::List && table.request.tries > 0) {
            table.count = values.count;
            table.id = values.opaque_id;
            table.fresh.clear();
            table.enters(Phase::Items, _now());
            if (table.count == 0) {
                _complete(message.sysid, table);
            } else {
                _askItem(message.sysid, table);
            }
        }
    } else if (message.msgid == MAVLINK_MSG_ID_MISSION_ITEM_INT) {
        mavlink_mission_item_int_t values;
        mavlink_msg_mission_item_int_decode(&message, &values);
        if (!toUs(values) || values.mission_type != part || table.phase != Phase::Items || values.seq != next) {
            return;                             // a copy
        }
        table.fresh.push_back({values.command, values.frame, values.autocontinue, {values.param1, values.param2, values.param3, values.param4},
                               values.x, values.y, values.z});
        table.enters(Phase::Items, _now());
        if (next + 1 == table.count) {
            _complete(message.sysid, table);
        } else {
            _askItem(message.sysid, table);
        }
    } else if (message.msgid == MAVLINK_MSG_ID_MISSION_ITEM) {
        mavlink_mission_item_t values;
        mavlink_msg_mission_item_decode(&message, &values);
        if (toUs(values) && values.mission_type == part && table.phase == Phase::Items && values.seq == next) {
            table.oldForm = true;               // its position is a float: 0.4 m
        }
    } else if (message.msgid == MAVLINK_MSG_ID_MISSION_ACK) {
        // PX4 names the part that it is busy with, and not the one that was asked for
        mavlink_mission_ack_t values;
        mavlink_msg_mission_ack_decode(&message, &values);
        if (!toUs(values) || values.type == MAV_MISSION_ACCEPTED) {
            return;
        }
        if (table.phase == Phase::List) {
            table.refusal = values.type;
        } else if (table.phase == Phase::Items && values.type == MAV_MISSION_DENIED && values.mission_type == part) {
            table.beginsAgain(_now(), _config.againAfter);      // ArduPilot: somebody uploads another plan right now
        } else if (table.phase == Phase::Items) {
            table.brokenOff = table.brokenOff.value_or(_now());
        }
    }
}

void Missions::_askList(uint8_t systemId, Table &table)
{
    mavlink_mission_request_list_t values{};
    toAutopilot(values, systemId, table.toRead.front());
    mavlink_message_t message{};
    (void) mavlink_msg_mission_request_list_encode(0, 0, &message, &values);        // the engine sets the sender
    if (table.request.send(_engine, _now(), message)) {
        ++table.of(table.toRead.front()).status.lists;
    }
}

void Missions::_askItem(uint8_t systemId, Table &table)
{
    mavlink_mission_request_int_t values{};
    toAutopilot(values, systemId, table.toRead.front());
    values.seq = uint16_t(table.fresh.size());
    mavlink_message_t message{};
    (void) mavlink_msg_mission_request_int_encode(0, 0, &message, &values);
    if (table.request.send(_engine, _now(), message)) {
        ++table.of(table.toRead.front()).status.reads;
    }
}

void Missions::_complete(uint8_t systemId, Table &table)
{
    const Part part = table.toRead.front();
    mavlink_mission_ack_t values{};
    toAutopilot(values, systemId, part);
    values.type = MAV_MISSION_ACCEPTED;
    mavlink_message_t message{};
    (void) mavlink_msg_mission_ack_encode(0, 0, &message, &values);
    (void) _engine.send(message);               // without it PX4 waits for more questions, and refuses the next part for 5 s

    const auto vehicle = _engine.vehicle(systemId);
    const uint8_t autopilot = vehicle ? vehicle->autopilot : uint8_t(MAV_AUTOPILOT_GENERIC);
    if (part == Part::Mission) {
        table.home = homeIsItem0(autopilot, part) && !table.fresh.empty() ? std::optional(table.fresh.front()) : std::nullopt;
    }
    Table::Read &read = table.of(part);
    read.items = part == Part::Mission ? missionFromVehicle(autopilot, std::move(table.fresh)) : std::move(table.fresh);
    read.status.count = int(read.items.size());
    read.status.id = table.id ? std::optional(table.id) : std::nullopt;
    _ends(systemId, table, State::Complete);
}

void Missions::_ends(uint8_t systemId, Table &table, State state, std::string why)
{
    Status &status = table.of(table.toRead.front()).status;
    status.state = state;
    status.why = std::move(why);
    table.fresh.clear();
    table.toRead.pop_front();
    table.beginsPart(_now());
    if (table.toRead.empty()) {
        table.phase = Table::Phase::Idle;
        _roundTrip.end(systemId);
    }
}

void Missions::upload(uint8_t, MissionPlan, const MissionItem &, UploadDone) { (void) _store; }
void Missions::clear(uint8_t, std::vector<Part>, UploadDone) {}
void Missions::checkBeforeArm(uint8_t, CheckDone) {}
std::optional<Missions::Current> Missions::current(uint8_t) const { return {}; }

void Missions::tick()
{
    for (const auto &[systemId, table] : _tables) {
        if (!table->toRead.empty()) {
            _tick(systemId, *table);
        }
    }
}

void Missions::_tick(uint8_t systemId, Table &table)
{
    using Phase = Table::Phase;
    const Time now = _now();
    const auto vehicle = _engine.vehicle(systemId);
    if (!vehicle || vehicle->lost) {
        while (!table.toRead.empty()) {
            _ends(systemId, table, State::Incomplete, vehicle ? "the vehicle was lost while its plan was read" : "this vehicle was never heard");
        }
        return;
    }
    if (table.phase == Phase::Trip && (_roundTrip.measured(systemId) || now - table.since >= _config.firstTripAtMost)) {
        table.enters(Phase::List, now);
    }
    if (table.phase == Phase::Again && now - table.since >= table.pause) {
        table.enters(Phase::List, now);
    }
    if (table.phase != Phase::List && table.phase != Phase::Items) {
        return;
    }
    if (table.restarts > _config.mostRestarts) {
        _ends(systemId, table, State::Incomplete, "it was begun again and again: the vehicle breaks it off, or its plan changes all the time");
        return;
    }

    const int number = missionItemNumber(vehicle->autopilot, table.toRead.front(), int(table.fresh.size()));
    const std::string item = number > 0 ? "item #" + std::to_string(number) : "the home position";
    if (table.brokenOff && now - *table.brokenOff >= _config.againAfter) {
        const int at = int(table.fresh.size());
        if (std::exchange(table.brokenOffAt, at) == at) {
            _ends(systemId, table, State::Incomplete, "the vehicle breaks it off at " + item);
        } else {
            table.beginsAgain(now, std::chrono::milliseconds(0));
        }
        return;
    }
    if (table.request.waits(now, _roundTrip.wait(systemId, std::max(0, table.request.tries - 1)))) {
        return;
    }
    if (table.phase == Phase::List) {
        if (table.request.over(_config.mostLists)) {
            _ends(systemId, table, State::Incomplete, table.refusal && table.request.refused == 0
                  ? std::string("the vehicle does not say how many items it has: ") + resultText(*table.refusal) : std::string(table.request.reason()));
        } else {
            _askList(systemId, table);
        }
    } else if (table.request.over(_config.mostReads)) {
        _ends(systemId, table, State::Incomplete, table.oldForm ? "the vehicle sends " + item + " only as a MISSION_ITEM, whose position is rounded"
              : item + " is missing: " + table.request.reason());
    } else {
        _askItem(systemId, table);
    }
}

} // namespace dh
