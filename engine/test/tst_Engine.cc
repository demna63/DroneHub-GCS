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

TEST_CASE("the link is lost after 3.5 s without a heartbeat, and back with the next one")
{
    World world;
    const auto [wire, id] = world.link();
    Vehicle vehicle;
    world.pass(5s, [&]() { wire->handler->received(vehicle.heartbeat()); });
    CHECK(world.count(Kind::VehicleLost) == 0);
    // Other messages do not count: only the heartbeat says that the autopilot runs
    for (int i = 0; i < 34; ++i) {
        wire->handler->received(vehicle.text("still here"));
        world.pass(100ms);
    }
    CHECK_FALSE(world.engine.vehicle(1)->lost);
    world.pass(200ms);
    CHECK(world.engine.vehicle(1)->lost);
    world.pass(10s);
    CHECK(world.count(Kind::VehicleLost) == 1);

    wire->handler->received(vehicle.heartbeat());
    CHECK_FALSE(world.engine.vehicle(1)->lost);
    CHECK(world.count(Kind::VehicleBack) == 1);
    CHECK(world.count(Kind::VehicleFound) == 1);        // the same one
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
