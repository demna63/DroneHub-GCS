#include <cstring>
#include <doctest.h>

#include "Fake.h"

using namespace fake;
using Kind = dh::Engine::Event::Kind;
using Why = dh::Engine::Sent::Why;

namespace {

int heartbeatsIn(const std::vector<mavlink_message_t> &messages)
{
    return int(std::count_if(messages.begin(), messages.end(), [](const auto &m) { return m.msgid == MAVLINK_MSG_ID_HEARTBEAT; }));
}

} // namespace

TEST_CASE("the heartbeat of the ground station: once a second, before and after a vehicle is there")
{
    World world;
    const auto [wire, id] = world.link();
    world.pass(10s);
    const auto sent = wire->takeSent();
    REQUIRE(sent.size() == 10);
    for (size_t i = 0; i < sent.size(); ++i) {
        CHECK(sent[i].msgid == MAVLINK_MSG_ID_HEARTBEAT);
        CHECK(sent[i].magic == MAVLINK_STX);
        CHECK(sent[i].sysid == 255);
        CHECK(sent[i].compid == MAV_COMP_ID_MISSIONPLANNER);
        CHECK(sent[i].seq == uint8_t(sent[0].seq + i));
        CHECK(mavlink_msg_heartbeat_get_type(&sent[i]) == MAV_TYPE_GCS);
        CHECK(mavlink_msg_heartbeat_get_autopilot(&sent[i]) == MAV_AUTOPILOT_INVALID);
    }
    Vehicle vehicle;
    wire->handler->received(vehicle.heartbeat());
    world.pass(20s);                                    // it is lost meanwhile
    CHECK(world.count(Kind::VehicleLost) == 1);
    const auto later = wire->takeSent();
    CHECK(later.size() == 20);
    CHECK(heartbeatsIn(later) == 20);                   // and nothing else is sent
}

TEST_CASE("after a pause of the engine there is one heartbeat, not all that were missed")
{
    World world;
    const auto [wire, id] = world.link();
    world.pass(2s);
    (void) wire->takeSent();
    world.now += 30s;
    world.engine.tick();
    world.engine.tick();
    CHECK(wire->takeSent().size() == 1);
}

TEST_CASE("a vehicle is an autopilot, not a camera, a gimbal or another ground station")
{
    World world;
    const auto [wire, id] = world.link();
    Vehicle camera{.componentId = MAV_COMP_ID_CAMERA, .type = MAV_TYPE_CAMERA, .autopilot = MAV_AUTOPILOT_INVALID};
    Vehicle station{.systemId = 254, .componentId = MAV_COMP_ID_MISSIONPLANNER, .type = MAV_TYPE_GCS, .autopilot = MAV_AUTOPILOT_INVALID};
    Vehicle odd{.systemId = 9, .type = MAV_TYPE_GCS, .autopilot = MAV_AUTOPILOT_INVALID};
    for (Vehicle *const other : {&camera, &station, &odd}) {
        wire->handler->received(other->heartbeat());
    }
    CHECK(world.engine.vehicles().empty());

    Vehicle vehicle{.autopilot = MAV_AUTOPILOT_PX4};
    wire->handler->received(vehicle.heartbeat());
    wire->handler->received(vehicle.heartbeat());
    const auto found = world.engine.vehicles();
    REQUIRE(found.size() == 1);
    CHECK(found[0].systemId == 1);
    CHECK(found[0].componentId == 1);
    CHECK(found[0].autopilot == MAV_AUTOPILOT_PX4);
    CHECK(found[0].type == MAV_TYPE_QUADROTOR);
    CHECK(found[0].customMode == 4);
    CHECK_FALSE(found[0].lost);
    CHECK(world.count(Kind::VehicleFound) == 1);
}

TEST_CASE("another ground station with the same id is reported once")
{
    World world;
    const auto [wire, id] = world.link();
    Vehicle twin{.systemId = 255, .componentId = MAV_COMP_ID_MISSIONPLANNER, .type = MAV_TYPE_GCS, .autopilot = MAV_AUTOPILOT_INVALID};
    wire->handler->received(twin.heartbeat());
    wire->handler->received(twin.heartbeat());
    CHECK(world.count(Kind::SameIdOnLink) == 1);
    CHECK(world.engine.vehicles().empty());
}

TEST_CASE("the link is lost after 3.5 s without any message of the autopilot, and back with the next heartbeat")
{
    World world;
    const auto [wire, id] = world.link();
    Vehicle vehicle;
    world.pass(5s, [&]() { wire->handler->received(vehicle.heartbeat()); });
    CHECK(world.count(Kind::VehicleLost) == 0);
    // Three heartbeats in a row get lost on a bad link, while the others come
    for (int i = 0; i < 60; ++i) {
        wire->handler->received(vehicle.text("still here"));
        world.pass(100ms);
    }
    CHECK_FALSE(world.engine.vehicle(1)->lost);
    world.pass(3200ms);
    CHECK_FALSE(world.engine.vehicle(1)->lost);
    world.pass(300ms);
    CHECK(world.engine.vehicle(1)->lost);
    world.pass(10s);
    CHECK(world.count(Kind::VehicleLost) == 1);

    wire->handler->received(vehicle.heartbeat());
    CHECK_FALSE(world.engine.vehicle(1)->lost);
    CHECK(world.count(Kind::VehicleBack) == 1);
    CHECK(world.count(Kind::VehicleFound) == 1);        // the same one
}

TEST_CASE("without a heartbeat for 10 s the vehicle is lost, whatever else comes; a camera does not count at all")
{
    for (const bool camera : {false, true}) {
        CAPTURE(camera);
        World world;
        const auto [wire, id] = world.link();
        Vehicle vehicle;
        world.pass(5s, [&]() { wire->handler->received(vehicle.heartbeat()); });
        Vehicle speaks = vehicle;
        if (camera) {
            speaks.componentId = MAV_COMP_ID_CAMERA;
        }
        std::optional<int> lostAt;
        for (int i = 0; i < 120; ++i) {
            wire->handler->received(speaks.text("still here"));
            world.pass(100ms);
            if (world.engine.vehicle(1)->lost && !lostAt) {
                lostAt = i;
            }
        }
        REQUIRE(lostAt);
        CHECK(*lostAt >= (camera ? 24 : 89));           // the last heartbeat is up to a second old
        CHECK(*lostAt <= (camera ? 36 : 101));
        CHECK(world.count(Kind::VehicleLost) == 1);
        wire->handler->received(vehicle.heartbeat());
        CHECK(world.count(Kind::VehicleBack) == 1);
    }
}

TEST_CASE("the share of lost messages, over the last seconds")
{
    World world;
    const auto [wire, id] = world.link();
    Vehicle vehicle;
    const auto fly = [&](int seconds, int losesOneOf) {
        for (int i = 0; i < seconds * 10; ++i) {
            const Bytes data = i % 10 == 0 ? vehicle.heartbeat() : vehicle.text("telemetry");
            if (!losesOneOf || i % losesOneOf != losesOneOf - 1) {
                wire->handler->received(data);
            }
            world.pass(100ms);
        }
    };
    wire->handler->received(vehicle.heartbeat());
    CHECK_FALSE(world.engine.vehicle(1)->lossPercent);      // too little to judge
    fly(10, 0);
    REQUIRE(world.engine.vehicle(1)->lossPercent);
    CHECK(*world.engine.vehicle(1)->lossPercent == doctest::Approx(0));
    fly(10, 5);
    CHECK(*world.engine.vehicle(1)->lossPercent == doctest::Approx(20).epsilon(0.15));
    CHECK(world.engine.vehicle(1)->messagesLost >= 19);
    fly(10, 0);
    CHECK(*world.engine.vehicle(1)->lossPercent == doctest::Approx(0));
}

TEST_CASE("two vehicles on two links: a message goes to the right one, with the ids of the engine")
{
    World world;
    const auto [first, firstId] = world.link();
    const auto [second, secondId] = world.link();
    Vehicle one{.systemId = 1};
    Vehicle two{.systemId = 2};
    first->handler->received(one.heartbeat());
    second->handler->received(two.heartbeat());

    CHECK(world.engine.send(commandTo(2)));
    CHECK(first->takeSent().empty());
    const auto sent = second->takeSent();
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].msgid == MAVLINK_MSG_ID_COMMAND_LONG);
    CHECK(sent[0].sysid == 255);
    CHECK(sent[0].compid == MAV_COMP_ID_MISSIONPLANNER);
    CHECK(mavlink_msg_command_long_get_target_system(&sent[0]) == 2);
    CHECK(mavlink_msg_command_long_get_param1(&sent[0]) == 148);

    CHECK_FALSE(world.engine.send(commandTo(3)));       // nobody knows it: not to the others either
    CHECK(first->takeSent().empty());
    CHECK(second->takeSent().empty());

    CHECK(world.engine.send(commandTo(0)));             // to all
    CHECK(first->takeSent().size() == 1);
    CHECK(second->takeSent().size() == 1);
}

TEST_CASE("one vehicle on two links: every message once, and the other link when the first one is lost")
{
    World world;
    const auto [first, firstId] = world.link();
    const auto [second, secondId] = world.link();
    int texts = 0;
    world.engine.listen({.messageId = MAVLINK_MSG_ID_STATUSTEXT}, [&](const mavlink_message_t &, int) { ++texts; });
    Vehicle radio, wifi;            // the autopilot numbers its messages for each link
    const auto both = [&]() {
        first->handler->received(radio.heartbeat());
        second->handler->received(wifi.heartbeat());
    };
    both();
    CHECK(world.engine.vehicles().size() == 1);
    CHECK(world.engine.vehicle(1)->link == firstId);
    first->handler->received(radio.text("hello"));
    second->handler->received(wifi.text("hello"));
    CHECK(texts == 1);

    world.pass(5s, both);
    CHECK(world.count(Kind::LinkChanged) == 0);         // does not go to and fro

    world.pass(5s, [&]() { second->handler->received(wifi.heartbeat()); });
    CHECK(world.engine.vehicle(1)->link == secondId);
    CHECK(world.count(Kind::LinkChanged) == 1);
    CHECK(world.count(Kind::VehicleLost) == 0);         // it was never gone
    second->handler->received(wifi.text("hello"));
    CHECK(texts == 2);
    (void) second->takeSent();
    CHECK(world.engine.send(commandTo(1)));
    CHECK(second->takeSent().size() == 1);

    world.pass(5s, both);                               // the first one is back: no reason to change again
    CHECK(world.engine.vehicle(1)->link == secondId);
}

TEST_CASE("a listener gets what it has asked for, and nothing after unlisten")
{
    World world;
    const auto [wire, id] = world.link();
    int all = 0, texts = 0, other = 0;
    const int listener = world.engine.listen({}, [&](const mavlink_message_t &, int) { ++all; });
    world.engine.listen({.systemId = 1, .messageId = MAVLINK_MSG_ID_STATUSTEXT}, [&](const mavlink_message_t &, int) { ++texts; });
    world.engine.listen({.systemId = 2}, [&](const mavlink_message_t &, int) { ++other; });
    Vehicle vehicle;
    wire->handler->received(vehicle.heartbeat());
    wire->handler->received(vehicle.text("hello"));
    world.engine.unlisten(listener);
    wire->handler->received(vehicle.text("hello"));
    CHECK(all == 2);
    CHECK(texts == 2);
    CHECK(other == 0);
}

TEST_CASE("a listener may stop listening, and stop others, while it is called")
{
    World world;
    const auto [wire, id] = world.link();
    int first = 0, second = 0, secondId = 0;
    int firstId = 0;
    firstId = world.engine.listen({}, [&](const mavlink_message_t &, int) { ++first; world.engine.unlisten(firstId); world.engine.unlisten(secondId); });
    secondId = world.engine.listen({}, [&](const mavlink_message_t &, int) { ++second; });
    Vehicle vehicle;
    wire->handler->received(vehicle.heartbeat());
    wire->handler->received(vehicle.heartbeat());
    CHECK(first == 1);
    CHECK(second == 0);
}

// The engine has a thread of its own: it must not say for a screen that hangs that the pilot is there (E1)

TEST_CASE("the heartbeat ends 3 s after the last sign of the pilot's side, and comes back with the next one")
{
    World world({.pilotSilentAfter = 3s});
    const auto [wire, id] = world.link();
    Vehicle vehicle;
    const auto heartbeats = [&](std::chrono::milliseconds time, bool pilot) {
        (void) wire->takeSent();
        world.pass(time, [&]() {
            wire->handler->received(vehicle.heartbeat());
            if (pilot) {
                world.engine.pilotIsThere();
            }
        });
        return heartbeatsIn(wire->takeSent());
    };
    CHECK(heartbeats(5s, false) == 0);                  // not before the first one
    CHECK(heartbeats(10s, true) >= 9);
    const int after = heartbeats(10s, false);           // of the last sign, less than 3 s
    CHECK(after >= 2);
    CHECK(after <= 3);
    CHECK(world.engine.send(commandTo(1)));             // whoever sends decides that for himself
    CHECK(heartbeats(5s, true) >= 4);
    CHECK(world.count(Kind::VehicleLost) == 0);
}

TEST_CASE("without a limit nobody has to say that the pilot is there")
{
    World world;
    const auto [wire, id] = world.link();
    world.pass(20s);
    CHECK(heartbeatsIn(wire->takeSent()) == 20);
}

TEST_CASE("a parameter that is written before an order also arrives before it: what was changed on the ground does not reach a vehicle that is armed already (#306)")
{
    World world;
    const auto [wire, link] = world.link();
    Vehicle vehicle{.systemId = 1};
    wire->handler->received(vehicle.heartbeat());
    world.pass(3s);
    wire->first.clear();
    mavlink_message_t set{}, read{}, list{}, arm{};
    mavlink_param_set_t value{};
    value.target_system = 1;
    value.target_component = 1;
    std::memcpy(value.param_id, "FENCE_ACTION", 12);
    value.param_value = 1;
    value.param_type = MAV_PARAM_TYPE_REAL32;
    (void) mavlink_msg_param_set_encode(99, 99, &set, &value);
    mavlink_param_request_read_t one{};
    one.target_system = 1;
    one.param_index = -1;
    (void) mavlink_msg_param_request_read_encode(99, 99, &read, &one);
    mavlink_param_request_list_t all{};
    all.target_system = 1;
    (void) mavlink_msg_param_request_list_encode(99, 99, &list, &all);
    mavlink_command_long_t order{};
    order.target_system = 1;
    order.target_component = 1;
    order.command = MAV_CMD_COMPONENT_ARM_DISARM;
    order.param1 = 1;
    (void) mavlink_msg_command_long_encode(99, 99, &arm, &order);

    // A reading is as much as it was: it waits behind the orders with everything else
    CHECK(world.engine.sendOn(link, read));
    CHECK(world.engine.sendOn(link, list));
    CHECK(wire->first.empty());
    // The write and then the order, both in front of what waits, in the order in which they were given
    CHECK(world.engine.sendOn(link, set));
    CHECK(world.engine.send(arm));
    std::vector<uint32_t> ids;
    dh::Decoder().feed(wire->first, [&](const mavlink_message_t &message) { ids.push_back(message.msgid); });
    CHECK(ids == std::vector<uint32_t>{MAVLINK_MSG_ID_PARAM_SET, MAVLINK_MSG_ID_COMMAND_LONG});
}

TEST_CASE("an order of the pilot is sent as one, whoever sends it and on whichever way. Nothing else is (#306)")
{
    World world;
    const auto [wire, link] = world.link();
    Vehicle vehicle{.systemId = 1};
    wire->handler->received(vehicle.heartbeat());
    const std::shared_ptr<Wire> taken = wire;   // a structured binding cannot be captured everywhere
    const auto firsts = [taken]() {
        std::vector<mavlink_message_t> all;
        dh::Decoder().feed(std::exchange(taken->first, {}), [&](const mavlink_message_t &message) { all.push_back(message); });
        return all;
    };
    const auto commandLong = [](uint16_t command, float param1 = 0, float param2 = 0) {
        mavlink_message_t message{};
        mavlink_command_long_t values{};
        values.target_system = 1;
        values.target_component = 1;
        values.command = command;
        values.param1 = param1;
        values.param2 = param2;
        (void) mavlink_msg_command_long_encode(99, 99, &message, &values);
        return message;
    };
    const auto commandInt = [](uint16_t command) {
        mavlink_message_t message{};
        mavlink_command_int_t values{};
        values.target_system = 1;
        values.target_component = 1;
        values.command = command;
        (void) mavlink_msg_command_int_encode(99, 99, &message, &values);
        return message;
    };
    world.pass(3s);                             // the heartbeats of the engine
    CHECK(firsts().empty());

    // As the app sends them through its link (Engine::sendOn): the emergency stop first of all
    const mavlink_message_t stop = commandLong(MAV_CMD_COMPONENT_ARM_DISARM, 0, 21196);
    CHECK(world.engine.sendOn(link, stop));
    REQUIRE(firsts().size() == 1);
    // Every command, also one that nobody here knows: else it would arrive behind an order that was given after it
    for (const uint16_t command : {uint16_t(MAV_CMD_COMPONENT_ARM_DISARM), uint16_t(MAV_CMD_DO_SET_MODE), uint16_t(MAV_CMD_NAV_TAKEOFF),
                                   uint16_t(MAV_CMD_NAV_VTOL_TAKEOFF), uint16_t(MAV_CMD_NAV_LAND), uint16_t(MAV_CMD_NAV_VTOL_LAND),
                                   uint16_t(MAV_CMD_NAV_RETURN_TO_LAUNCH), uint16_t(MAV_CMD_DO_REPOSITION), uint16_t(MAV_CMD_DO_ORBIT),
                                   uint16_t(MAV_CMD_DO_FIGURE_EIGHT), uint16_t(MAV_CMD_DO_VTOL_TRANSITION), uint16_t(MAV_CMD_DO_PAUSE_CONTINUE),
                                   uint16_t(MAV_CMD_DO_CHANGE_SPEED), uint16_t(MAV_CMD_MISSION_START), uint16_t(MAV_CMD_DO_FLIGHTTERMINATION),
                                   uint16_t(MAV_CMD_RUN_PREARM_CHECKS), uint16_t(31000)}) {
        CAPTURE(command);
        CHECK(world.engine.sendOn(link, commandLong(command)));
        CHECK(world.engine.send(commandInt(command)));
        const auto sent = firsts();
        REQUIRE(sent.size() == 2);
        CHECK(sent[0].msgid == MAVLINK_MSG_ID_COMMAND_LONG);
        CHECK(sent[1].msgid == MAVLINK_MSG_ID_COMMAND_INT);
    }
    mavlink_message_t mode{};
    mavlink_set_mode_t values{};
    values.target_system = 1;
    (void) mavlink_msg_set_mode_encode(99, 99, &mode, &values);
    CHECK(world.engine.send(mode));
    CHECK(firsts().size() == 1);

    // A place to go to and another height, as the app sends them: no commands, and orders all the same
    mavlink_message_t local{}, global{}, jump{}, there{}, thereInt{}, item{}, itemInt{};
    mavlink_set_position_target_local_ned_t localValues{};
    localValues.target_system = 1;
    (void) mavlink_msg_set_position_target_local_ned_encode(99, 99, &local, &localValues);
    mavlink_set_position_target_global_int_t globalValues{};
    globalValues.target_system = 1;
    (void) mavlink_msg_set_position_target_global_int_encode(99, 99, &global, &globalValues);
    mavlink_mission_set_current_t jumpValues{};
    jumpValues.target_system = 1;
    jumpValues.seq = 3;
    (void) mavlink_msg_mission_set_current_encode(99, 99, &jump, &jumpValues);
    mavlink_mission_item_t old{};
    old.target_system = 1;
    old.current = 2;
    (void) mavlink_msg_mission_item_encode(99, 99, &there, &old);
    old.current = 0;                            // of an upload
    (void) mavlink_msg_mission_item_encode(99, 99, &item, &old);
    mavlink_mission_item_int_t oldInt{};
    oldInt.target_system = 1;
    oldInt.current = 3;
    (void) mavlink_msg_mission_item_int_encode(99, 99, &thereInt, &oldInt);
    oldInt.current = 1;
    (void) mavlink_msg_mission_item_int_encode(99, 99, &itemInt, &oldInt);
    for (const mavlink_message_t &one : {local, global, jump, there, thereInt}) {
        CAPTURE(one.msgid);
        CHECK(world.engine.sendOn(link, one));
        CHECK(firsts().size() == 1);
    }
    CHECK(world.engine.sendOn(link, item));
    CHECK(world.engine.sendOn(link, itemInt));
    CHECK(firsts().empty());

    // An item of an upload, cut off just before "current": the checksum is written there when the message is closed. What it is
    // has to be known before that, or nearly every item of a plan would go in front of the others
    for (uint16_t seq = 0; seq < 8; seq++) {
        CAPTURE(seq);
        mavlink_message_t cut{}, cutInt{};
        mavlink_mission_item_t plain{};
        plain.target_system = 1;
        plain.target_component = 1;
        plain.seq = seq;
        plain.command = MAV_CMD_NAV_WAYPOINT;
        (void) mavlink_msg_mission_item_encode(99, 99, &cut, &plain);
        mavlink_mission_item_int_t plainInt{};
        plainInt.target_system = 1;
        plainInt.target_component = 1;
        plainInt.seq = seq;
        plainInt.command = MAV_CMD_NAV_WAYPOINT;
        (void) mavlink_msg_mission_item_int_encode(99, 99, &cutInt, &plainInt);
        REQUIRE(cut.len == 34);                 // target_component is the last byte, frame and current are zeros
        REQUIRE(cutInt.len == 34);
        CHECK(world.engine.sendOn(link, cut));
        CHECK(world.engine.sendOn(link, cutInt));
        CHECK(firsts().empty());
    }

    // To everybody, and with nothing but the command: its zeros at the end are cut off, the high byte of the command with them
    mavlink_message_t land{};
    mavlink_command_long_t toAll{};
    toAll.command = MAV_CMD_NAV_LAND;
    (void) mavlink_msg_command_long_encode(99, 99, &land, &toAll);
    REQUIRE(land.len < 30);
    CHECK(world.engine.send(land));
    CHECK(firsts().size() == 1);

    // What is no order: a question, a transfer, and what comes right behind an order
    CHECK(world.engine.send(stop));
    CHECK(world.engine.send(commandTo(1)));     // MAV_CMD_REQUEST_MESSAGE
    CHECK(world.engine.send(commandLong(MAV_CMD_SET_MESSAGE_INTERVAL)));
    mavlink_message_t count{}, read{};
    mavlink_mission_count_t plan{};
    plan.target_system = 1;
    (void) mavlink_msg_mission_count_encode(99, 99, &count, &plan);
    mavlink_param_request_read_t param{};
    param.target_system = 1;
    (void) mavlink_msg_param_request_read_encode(99, 99, &read, &param);
    CHECK(world.engine.send(count));
    CHECK(world.engine.sendOn(link, read));
    world.pass(2s);
    const auto sent = firsts();
    REQUIRE(sent.size() == 1);                  // only the stop
    CHECK(mavlink_msg_command_long_get_param2(&sent[0]) == 21196.f);
}

TEST_CASE("what goes to everybody can be sent on one link only, and what has a target goes its own way")
{
    World world;
    const auto [one, first] = world.link();
    const auto [two, second] = world.link();
    Vehicle a{.systemId = 1}, b{.systemId = 2};
    one->handler->received(a.heartbeat());
    two->handler->received(b.heartbeat());
    mavlink_message_t all{};
    mavlink_gps_rtcm_data_t values{};
    (void) mavlink_msg_gps_rtcm_data_encode(0, 0, &all, &values);

    CHECK(world.engine.sendOn(second, all));
    CHECK(one->takeSent().empty());
    const auto came = two->takeSent();
    REQUIRE(came.size() == 1);
    CHECK(came[0].msgid == MAVLINK_MSG_ID_GPS_RTCM_DATA);
    CHECK(came[0].sysid == 255);

    CHECK(world.engine.sendOn(second, commandTo(1)));   // its vehicle is on the other one
    CHECK(one->takeSent().size() == 1);
    CHECK(two->takeSent().empty());

    CHECK(world.engine.sendOn(77, all).why == Why::LinkClosed);
    two->breaks();
    CHECK(world.engine.sendOn(second, all).why == Why::LinkClosed);
    CHECK(one->takeSent().empty());
    CHECK(world.engine.sendOn(first, all));
    mavlink_message_t unknown = all;
    unknown.msgid = 0xFFFFFE;
    CHECK(world.engine.sendOn(first, unknown).why == Why::UnknownMessage);
}
