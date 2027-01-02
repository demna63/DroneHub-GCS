#include <doctest.h>

#include <cmath>
#include <limits>

#include "FakeCommands.h"

#include <optional>

using namespace fake;

// doctest writes them when a check fails
namespace dh {
static doctest::String toString(CommandSender::How how)
{
    constexpr const char *kNames[] = {"Done", "Refused", "NotDone", "Unknown", "Replaced", "NotSent"};
    return kNames[size_t(how)];
}
} // namespace dh

namespace {
const auto isArmOrDisarm = [](const mavlink_command_long_t &command) { return command.command == kArm; };

/// 200 ms there and 200 ms back, and that is known
struct SlowWorld : CommandWorld
{
    SlowWorld()
    {
        vehicle.there = vehicle.back = 200ms;
        order(mode(5));
        run(20s);
        results.clear();
        vehicle.sent.clear();
        vehicle.got.clear();
    }
    int arms() const
    {
        return int(std::ranges::count_if(vehicle.sent, [](const auto &command) { return command.command == kArm && command.param1 == 1; }));
    }
};

/// Its link closes while something is sent, and who hears of that orders something at once
struct BreakingWorld : World
{
    struct Breaks : fake::Transport
    {
        Breaks(std::shared_ptr<Wire> to, int &at) : fake::Transport(to), wire(std::move(to)), in(at) {}
        bool send(std::span<const uint8_t> data, Peer to) override
        {
            if (in > 0 && --in == 0) {
                wire->breaks();
                return false;
            }
            return fake::Transport::send(data, to);
        }
        std::shared_ptr<Wire> wire;
        int &in;
    };
    int in = 0;                         ///< at the n-th message
    std::shared_ptr<Wire> wire = std::make_shared<Wire>();
    dh::RoundTrip trip{engine, [this]() { return now; }};
    std::unique_ptr<dh::CommandSender> sender = std::make_unique<dh::CommandSender>(engine, trip, [this]() { return now; });
    std::vector<How> told;
    dh::CommandSender::Done done = [this](const auto &result) { told.push_back(result.how); };
    std::function<void()> then;

    BreakingWorld()
    {
        engine.addLink(std::make_unique<Breaks>(wire, in));
        Vehicle vehicle;
        wire->handler->received(vehicle.heartbeat());
        engine.onEvent([this](const dh::Engine::Event &event) {
            if (event.kind == dh::Engine::Event::Kind::LinkClosed && then) {
                std::exchange(then, {})();
            }
        });
    }
    void run(std::chrono::milliseconds time)
    {
        for (auto passed = 0ms; passed < time; passed += 10ms) {
            now += 10ms;
            engine.tick();
            trip.tick();
            if (sender) {
                sender->tick();
            }
        }
    }
};
}

TEST_SUITE_BEGIN("commands");

TEST_CASE("done is what a heartbeat shows, and the command went out once, exactly as it was ordered")
{
    CommandWorld world;
    world.order(arm());
    CHECK(world.sender->open(1, kArm));
    world.run(300ms);
    REQUIRE(world.results.size() == 1);
    CHECK(world.results[0].how == How::Done);
    CHECK(world.results[0].result == uint8_t(MAV_RESULT_ACCEPTED));
    CHECK(world.results[0].sent == 1);
    CHECK(!world.sender->open(1, kArm));
    world.run(20s);
    CHECK(world.results.size() == 1);
    REQUIRE(world.vehicle.sent.size() == 1);
    const mavlink_command_long_t &sent = world.vehicle.sent[0];
    CHECK(sent.target_system == 1);
    CHECK(sent.target_component == MAV_COMP_ID_AUTOPILOT1);
    CHECK(sent.confirmation == 0);
    CHECK(sent.param1 == 1);
    CHECK(sent.param2 == 0);
    CHECK(sent.param7 == 0);
}

TEST_CASE("what CommandSender orders is sent as an order, so that it goes out before a transfer that waits on the link (#306)")
{
    CommandWorld world;
    world.run(3s);                              // heartbeats, and what the engine asks by itself
    CHECK(world.wire->first.empty());
    world.order(arm());
    world.run(300ms);
    REQUIRE(world.results.size() == 1);
    std::vector<mavlink_message_t> first;
    dh::Decoder().feed(world.wire->first, [&](const mavlink_message_t &message) { first.push_back(message); });
    REQUIRE(first.size() == 1);
    REQUIRE(first[0].msgid == MAVLINK_MSG_ID_COMMAND_LONG);
    CHECK(mavlink_msg_command_long_get_command(&first[0]) == MAV_CMD_COMPONENT_ARM_DISARM);
    world.wire->first.clear();
    world.run(5s);
    CHECK(world.wire->first.empty());
}

TEST_CASE("accepted, but the vehicle does not show it: never done")
{
    CommandWorld world;
    world.vehicle.does = false;
    SUBCASE("arm: asked once") {
        world.order(arm());
        world.run(30s);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::NotDone);
        CHECK(world.results[0].sent == 1);
        CHECK(world.count(kArm) == 1);
    }
    SUBCASE("mode: asked as often as it may be") {
        world.order(mode(6));
        world.run(30s);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::NotDone);
        CHECK(world.results[0].sent == 3);
        CHECK(world.count(kMode) == 3);
    }
    CHECK(world.results[0].result == uint8_t(MAV_RESULT_ACCEPTED));
    CHECK(world.results[0].why.reason == dh::CommandSender::Reason::NotDone);
}

TEST_CASE("to arm, to take off and to start the mission are sent once, whatever was ordered and whatever is lost")
{
    CommandWorld world;
    Order order = arm();
    SUBCASE("arm") {}
    SUBCASE("take off") { order.command = MAV_CMD_NAV_TAKEOFF; }
    SUBCASE("take off of a VTOL") { order.command = MAV_CMD_NAV_VTOL_TAKEOFF; }
    SUBCASE("take off, with a local position") { order.command = MAV_CMD_NAV_TAKEOFF_LOCAL; }
    SUBCASE("start the mission") { order.command = MAV_CMD_MISSION_START; order.params = {}; }
    order.most = 5;
    REQUIRE(dh::CommandSender::onlyOnce(order));
    const uint16_t number = order.command;
    for (const bool ackLost : {false, true}) {
        CAPTURE(ackLost);
        CommandWorld one;
        one.vehicle.does = false;
        one.vehicle.losesAcks = ackLost;
        if (!ackLost) {
            one.vehicle.loses = [number](const auto &command) { return command.command == number; };
        }
        one.order(order);
        one.run(60s);
        CHECK(one.count(number) == 1);
        REQUIRE(one.results.size() == 1);
        CHECK(one.results[0].how == How::Unknown);
        CHECK(one.results[0].why.reason == dh::CommandSender::Reason::NoAnswerMayArrive);
        CHECK(one.results[0].sent == 1);
        CHECK(!one.results[0].result);
    }
    CHECK(!dh::CommandSender::onlyOnce(disarm()));
    CHECK(!dh::CommandSender::onlyOnce(mode(6)));
}

TEST_CASE("only the answer is lost: done all the same, and nothing is sent again")
{
    CommandWorld world;
    world.vehicle.losesAcks = true;
    world.order(arm());
    world.run(500ms);
    REQUIRE(world.results.size() == 1);
    CHECK(world.results[0].how == How::Done);
    CHECK(!world.results[0].result);
    world.run(20s);
    CHECK(world.count(kArm) == 1);
}

TEST_CASE("an arm that nobody has answered may still come: another one has to wait, to disarm does not")
{
    CommandWorld world;
    world.vehicle.loses = isArmOrDisarm;
    world.order(arm());
    world.run(1600ms);
    REQUIRE(world.results.size() == 1);
    REQUIRE(world.results[0].how == How::Unknown);
    world.vehicle.loses = {};
    SUBCASE("again at once") {
        world.order(arm());
        REQUIRE(world.results.size() == 2);
        CHECK(world.results[1].how == How::NotSent);
        CHECK(world.results[1].why != "");
        CHECK(world.count(kArm) == 1);
    }
    SUBCASE("again just before twice the wait is over") {
        world.run(2800ms);
        world.order(arm());
        REQUIRE(world.results.size() == 2);
        CHECK(world.results[1].how == How::NotSent);
    }
    SUBCASE("again after it") {
        world.run(3500ms);
        world.order(arm());
        world.run(300ms);
        REQUIRE(world.results.size() == 2);
        CHECK(world.results[1].how == How::Done);
    }
    SUBCASE("again after it, but nothing has been heard since") {
        world.vehicle.beats = false;
        world.run(3100ms);
        world.order(arm());
        REQUIRE(world.results.size() == 2);
        CHECK(world.results[1].how == How::NotSent);
    }
    SUBCASE("to disarm, and then an arm is still refused") {
        world.order(disarm());
        world.run(300ms);
        REQUIRE(world.results.size() == 2);
        CHECK(world.results[1].how == How::Done);
        world.order(arm());
        REQUIRE(world.results.size() == 3);
        CHECK(world.results[2].how == How::NotSent);
    }
    SUBCASE("another vehicle has nothing to do with it") {
        Vehicle other;
        other.systemId = 2;
        world.wire->handler->received(other.heartbeat());
        Order order = arm();
        order.systemId = 2;
        world.order(order);
        CHECK(world.results.size() == 1);
        CHECK(world.sender->open(2, kArm));
    }
}

TEST_CASE("to disarm is sent up to five times, and not once more when the vehicle shows it")
{
    CommandWorld world;
    world.vehicle.armed = true;
    world.run(1s);
    int lost = 0;
    SUBCASE("the first two are lost") {
        world.vehicle.loses = [&lost](const auto &command) { return command.command == kArm && lost++ < 2; };
        world.order(disarm());
        world.run(30s);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::Done);
        CHECK(world.results[0].sent == 3);
        CHECK(world.count(kArm) == 3);
    }
    SUBCASE("all are lost") {
        world.vehicle.loses = isArmOrDisarm;
        world.order(disarm());
        world.run(60s);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::NotDone);
        CHECK(!world.results[0].result);
        CHECK(world.results[0].sent == 5);
        CHECK(world.count(kArm) == 5);
    }
}

TEST_CASE("after a standstill nothing is sent again that was sent before it, and what the vehicle says still counts")
{
    for (const bool disarms : {false, true}) {
        CAPTURE(disarms);
        CommandWorld world;
        world.vehicle.armed = true;
        world.run(1s);
        bool onlyAnswerIsLost = false;
        SUBCASE("it has not arrived") {}
        SUBCASE("only its answer is lost") { onlyAnswerIsLost = true; }
        const uint16_t command = disarms ? uint16_t(kArm) : uint16_t(MAV_CMD_DO_SET_MODE);
        world.vehicle.loses = [&](const auto &one) { return one.command == command && !onlyAnswerIsLost; };
        world.order(disarms ? disarm() : mode(6));
        REQUIRE(world.count(command) == 1);
        world.now += 10s;
        world.wire->handler->received(world.vehicle.heartbeat());       // it has waited to be read
        world.vehicle.loses = {};
        world.run(30s);
        CHECK(world.count(command) == 1);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == (onlyAnswerIsLost ? How::Done : How::Unknown));
        if (!onlyAnswerIsLost) {
            CHECK(world.results[0].why.reason == dh::CommandSender::Reason::StoodStill);
        }
        // The next one is an order as always
        world.order(disarms ? disarm() : mode(6));
        world.run(5s);
        CHECK(world.results.size() == 2);
        CHECK(world.results.back().how == How::Done);
    }
}

TEST_CASE("to disarm ends an open arm, which is not called done; an arm ends nothing")
{
    CommandWorld world;
    world.vehicle.there = 200ms;
    world.vehicle.back = 200ms;
    SUBCASE("disarm after arm") {
        world.order(arm());
        world.run(50ms);
        world.order(disarm());
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::Replaced);
        world.run(1s);
        REQUIRE(world.results.size() == 2);
        CHECK(world.results[1].how == How::Done);
        CHECK(!world.vehicle.armed);
        world.order(arm());                 // nobody has answered the first one: it may still come
        REQUIRE(world.results.size() == 3);
        CHECK(world.results[2].how == How::NotSent);
    }
    SUBCASE("disarm after an arm that was accepted, and arm again") {
        world.vehicle.back = 5ms;
        world.vehicle.does = false;
        world.order(arm());
        world.run(300ms);
        world.order(disarm());
        world.run(1s);
        REQUIRE(world.results.size() == 2);
        CHECK(world.results[0].how == How::Replaced);
        CHECK(world.results[0].result == uint8_t(MAV_RESULT_ACCEPTED));
        world.order(arm());
        CHECK(world.results.size() == 2);
        CHECK(world.sender->open(1, kArm));
    }
    SUBCASE("arm after disarm") {
        world.vehicle.armed = true;
        world.order(disarm());
        world.run(50ms);
        Order order = arm();
        order.newest = true;
        world.order(order);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::NotSent);
        CHECK(world.count(kArm) == 1);
    }
    SUBCASE("arm after arm") {
        world.order(arm());
        world.run(50ms);
        world.order(arm());
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::NotSent);
        world.run(5s);
        CHECK(world.count(kArm) == 1);
        REQUIRE(world.results.size() == 2);
        CHECK(world.results[1].how == How::Done);
    }
}

TEST_CASE("a newer mode replaces the older one, which is not sent again")
{
    CommandWorld world;
    world.vehicle.loses = [](const auto &command) { return command.command == kMode && command.param2 == 6; };
    world.order(mode(6));
    world.run(500ms);
    world.order(mode(9));
    REQUIRE(world.results.size() == 1);
    CHECK(world.results[0].how == How::Replaced);
    world.run(20s);
    REQUIRE(world.results.size() == 2);
    CHECK(world.results[1].how == How::Done);
    CHECK(world.vehicle.mode == 9);
    REQUIRE(world.count(kMode) == 2);
    CHECK(world.vehicle.sent.back().param2 == 9);
}

TEST_CASE("the answer to the one before proves nothing about this one")
{
    CommandWorld world;
    world.vehicle.there = world.vehicle.back = 500ms;
    world.run(3s);
    world.order(mode(6));               // the vehicle has it after 500 ms, and we its answer after 1 s
    world.run(900ms);
    SUBCASE("accepted, but the new one is lost") {
        world.vehicle.loses = [](const auto &command) { return command.command == kMode; };
        world.order(mode(9, 1));
        world.run(10s);
        REQUIRE(world.results.size() == 2);
        CHECK(world.results[1].how == How::NotDone);
        CHECK(!world.results[1].result);
    }
    SUBCASE("refused, but the new one is done") {
        world.later.clear();
        world.after(100ms, [&]() { world.ack(kMode, MAV_RESULT_FAILED); });
        world.order(mode(9));
        world.run(10s);
        REQUIRE(world.results.size() == 2);
        CHECK(world.results[1].how == How::Done);
        CHECK(world.results[1].sent == 1);
    }
}

TEST_CASE("a heartbeat that has left before the command came does not count")
{
    CommandWorld world;
    world.vehicle.there = world.vehicle.back = 1s;
    world.order(mode(6));               // measures the round trip, too
    world.run(10s);
    REQUIRE(world.vehicle.mode == 6);
    world.results.clear();
    // The vehicle changes to 9 by itself now, and the heartbeats on the way still say 6
    world.vehicle.mode = 9;
    world.vehicle.loses = [](const auto &command) { return command.command == kMode; };
    world.order(mode(6, 1));
    world.run(20s);
    REQUIRE(world.results.size() == 1);
    CHECK(world.results[0].how == How::NotDone);
}

TEST_CASE("only an old heartbeat says that it is not so, then nothing comes: unknown")
{
    CommandWorld world;
    world.vehicle.losesAcks = true;
    world.order(mode(9));                   // measures the round trip
    world.run(3s);
    REQUIRE(world.results.size() == 1);
    world.vehicle.there = world.vehicle.back = 100ms;
    world.vehicle.beats = false;
    world.order(mode(6, 1));
    world.beat(world.vehicle);
    world.run(3s);
    REQUIRE(world.results.size() == 2);
    CHECK(world.results[1].how == How::Unknown);
}

TEST_CASE("refused: only when a heartbeat after that shows that it is not so. Not sent again")
{
    CommandWorld world;
    world.vehicle.answers = {MAV_RESULT_FAILED};
    SUBCASE("it is so") {
        for (const uint8_t result : {MAV_RESULT_FAILED, MAV_RESULT_DENIED, MAV_RESULT_TEMPORARILY_REJECTED, MAV_RESULT_UNSUPPORTED}) {
            CAPTURE(int(result));
            world.results.clear();
            world.vehicle.sent.clear();
            world.vehicle.answers = {result};
            world.order(mode(6));
            world.run(10s);
            REQUIRE(world.results.size() == 1);
            CHECK(world.results[0].how == How::Refused);
            CHECK(world.results[0].result == result);
            CHECK(world.count(kMode) == 1);
        }
    }
    SUBCASE("an arm that is refused can be ordered again at once") {
        world.order(arm());
        world.run(200ms);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::Refused);
        world.order(arm());
        world.run(200ms);
        REQUIRE(world.results.size() == 2);
        CHECK(world.results[1].how == How::Done);
    }
    SUBCASE("but the vehicle has it: somebody else, or a copy") {
        world.vehicle.mode = 6;
        world.order(mode(6));
        world.run(10s);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::Done);
    }
    SUBCASE("no heartbeat after it") {
        world.vehicle.beats = false;
        world.order(arm());
        world.run(3s);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::Unknown);
        CHECK(world.results[0].result == uint8_t(MAV_RESULT_FAILED));
    }
}

TEST_CASE("accepted, and then a copy is refused: ArduCopter does so with a takeoff in the air. No refusal")
{
    CommandWorld world;
    world.vehicle.does = false;
    world.order(arm());
    world.run(100ms);
    world.ack(kArm, MAV_RESULT_FAILED);
    world.run(700ms);
    CHECK(world.results.empty());
    world.vehicle.armed = true;             // it takes its time
    world.run(500ms);
    REQUIRE(world.results.size() == 1);
    CHECK(world.results[0].how == How::Done);
}

TEST_CASE("answers that are not for us do not count")
{
    CommandWorld world;
    world.vehicle.losesAcks = true;
    world.vehicle.does = false;
    world.order(mode(6, 1));
    world.run(50ms);
    SUBCASE("to another station") { world.vehicle.station = 240; world.ack(kMode, MAV_RESULT_FAILED); }
    SUBCASE("to another program of ours") { world.vehicle.stationComponent = 1; world.ack(kMode, MAV_RESULT_FAILED); }
    SUBCASE("to nobody: PX4 answers its own commands so") {
        world.vehicle.station = world.vehicle.stationComponent = 0;
        world.ack(kMode, MAV_RESULT_FAILED);
    }
    SUBCASE("of another component") { world.vehicle.componentId = MAV_COMP_ID_GIMBAL; world.ack(kMode, MAV_RESULT_FAILED); world.vehicle.componentId = 1; }
    SUBCASE("to another command") { world.ack(kArm, MAV_RESULT_FAILED); }
    world.run(10s);
    REQUIRE(world.results.size() == 1);
    CHECK(world.results[0].how == How::NotDone);
    CHECK(!world.results[0].result);
}

TEST_CASE("in progress: not sent again, and the wait begins anew each time")
{
    CommandWorld world;
    world.vehicle.does = false;
    world.vehicle.answers = {MAV_RESULT_IN_PROGRESS};
    world.order(mode(6));
    SUBCASE("done 4 s later (#227)") {
        world.run(4s);
        CHECK(world.results.empty());
        world.vehicle.mode = 6;
        world.ack(kMode, MAV_RESULT_ACCEPTED);
        world.run(500ms);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::Done);
    }
    SUBCASE("again and again, then done") {
        for (int i = 0; i < 5; ++i) {
            world.run(4500ms);
            world.ack(kMode, MAV_RESULT_IN_PROGRESS);
        }
        CHECK(world.results.empty());
        world.vehicle.mode = 6;
        world.run(1s);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::Done);
    }
    SUBCASE("then silence") {
        world.run(4900ms);
        CHECK(world.results.empty());
        world.run(500ms);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::Unknown);
        CHECK(world.results[0].result == uint8_t(MAV_RESULT_IN_PROGRESS));
    }
    SUBCASE("a copy is rejected while the first one is worked on: no refusal") {
        world.run(1s);
        world.ack(kMode, MAV_RESULT_TEMPORARILY_REJECTED);
        world.run(1s);
        CHECK(world.results.empty());
        world.vehicle.mode = 6;
        world.ack(kMode, MAV_RESULT_ACCEPTED);
        world.run(500ms);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::Done);
    }
    SUBCASE("a refusal came just before it, to a copy: it has begun all the same") {
        world.run(1s);
        world.ack(kMode, MAV_RESULT_FAILED);
        world.ack(kMode, MAV_RESULT_IN_PROGRESS);
        world.run(4s);
        CHECK(world.results.empty());
        world.vehicle.mode = 6;
        world.ack(kMode, MAV_RESULT_ACCEPTED);
        world.run(500ms);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::Done);
    }
    SUBCASE("refused in the end") {
        world.run(1s);
        world.ack(kMode, MAV_RESULT_FAILED);
        world.run(1s);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::Refused);
        CHECK(world.results[0].result == uint8_t(MAV_RESULT_FAILED));
    }
    SUBCASE("PX4 breaks it off because of a copy, and begins again") {
        world.run(1s);
        world.ack(kMode, MAV_RESULT_CANCELLED);
        world.run(100ms);
        world.ack(kMode, MAV_RESULT_IN_PROGRESS);
        world.run(4s);
        CHECK(world.results.empty());
        world.vehicle.mode = 6;
        world.run(1s);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::Done);
    }
    SUBCASE("accepted in the end, but not done") {
        world.run(1s);
        world.ack(kMode, MAV_RESULT_ACCEPTED);
        world.run(20s);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::NotDone);
    }
    SUBCASE("broken off for good") {
        world.run(1s);
        world.ack(kMode, MAV_RESULT_CANCELLED);
        world.run(4s);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::Refused);
        CHECK(world.results[0].result == uint8_t(MAV_RESULT_CANCELLED));
    }
    CHECK(world.count(kMode) == 1);
}

TEST_CASE("a result that we do not know is a refusal, with its number")
{
    CommandWorld world;
    world.vehicle.answers = {200};
    world.order(mode(6));
    world.run(3s);
    REQUIRE(world.results.size() == 1);
    CHECK(world.results[0].how == How::Refused);
    CHECK(world.results[0].result == uint8_t(200));
}

TEST_CASE("without a state to see the last answer decides")
{
    CommandWorld world;
    Order order{.systemId = 1, .command = MAV_CMD_RUN_PREARM_CHECKS, .most = 3};
    SUBCASE("accepted") {
        world.order(order);
        world.run(100ms);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::Done);
    }
    SUBCASE("refused") {
        world.vehicle.answers = {MAV_RESULT_FAILED};
        world.order(order);
        world.run(100ms);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::Refused);
    }
    SUBCASE("no answer") {
        world.vehicle.losesAcks = true;
        world.order(order);
        world.run(20s);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::Unknown);
        CHECK(world.results[0].sent == 3);
    }
}

TEST_CASE("no more than four are open with a vehicle: the fifth waits, but an arm does not")
{
    CommandWorld world;
    world.vehicle.losesAcks = true;
    for (uint16_t number = 0; number < 5; ++number) {
        world.order({.systemId = 1, .command = uint16_t(MAV_CMD_DO_SET_SERVO + number), .most = 1});
    }
    CHECK(world.vehicle.sent.size() == 4);
    world.order(arm());
    REQUIRE(world.results.size() == 1);
    CHECK(world.results[0].how == How::NotSent);
    CHECK(world.count(kArm) == 0);
    world.ack(MAV_CMD_DO_SET_SERVO, MAV_RESULT_ACCEPTED);
    world.run(50ms);
    REQUIRE(world.results.size() == 2);
    CHECK(world.results[1].how == How::Done);
    CHECK(world.vehicle.sent.size() == 5);
    world.run(10s);
    CHECK(world.results.size() == 6);
}

TEST_CASE("a slow link: 2 s there and back. Nothing is sent twice, and no answer is too late")
{
    CommandWorld world;
    world.vehicle.there = world.vehicle.back = 1s;
    // What it takes is measured with the first command
    world.order(mode(6));
    world.run(10s);
    world.results.clear();
    world.vehicle.sent.clear();
    world.order(mode(9));
    world.run(10s);
    REQUIRE(world.results.size() == 1);
    CHECK(world.results[0].how == How::Done);
    CHECK(world.count(kMode) == 1);
}

TEST_CASE("the vehicle is lost while a command is open: unknown, and nothing is sent when it is back")
{
    CommandWorld world;
    world.vehicle.loses = [](const auto &) { return true; };
    world.vehicle.beats = false;
    Order order = mode(6, 100);
    world.order(order);
    world.run(6s);
    REQUIRE(world.results.size() == 1);
    CHECK(world.results[0].how == How::Unknown);
    CHECK(!world.sender->open(1, kMode));
    const size_t before = world.vehicle.sent.size();
    world.vehicle.beats = true;
    world.vehicle.loses = {};
    world.run(20s);
    CHECK(world.vehicle.sent.size() == before);
    CHECK(world.results.size() == 1);
}

TEST_CASE("the last heartbeat is older than 3 s: an arm and a mode are not sent, to disarm is")
{
    CommandWorld world;
    world.vehicle.beats = false;
    SUBCASE("not lost yet") { world.run(3300ms); }
    SUBCASE("lost") { world.run(10s); }
    Order order = arm();
    order.evenIfSilent = true;
    world.order(order);
    world.order(mode(6));
    REQUIRE(world.results.size() == 2);
    CHECK(world.results[0].how == How::NotSent);
    CHECK(world.results[1].how == How::NotSent);
    CHECK(world.vehicle.sent.empty());
    world.order(disarm());
    CHECK(world.count(kArm) == 1);
    world.run(60s);
    CHECK(world.count(kArm) >= 1);
    CHECK(world.count(kArm) <= 5);
    REQUIRE(world.results.size() == 3);
    CHECK(world.results[2].how == How::Unknown);
}

TEST_CASE("nothing is sent to a vehicle that is not known, or when there are two with its number")
{
    CommandWorld world;
    SUBCASE("not known") {
        Order order = disarm();
        order.systemId = 7;
        world.order(order);
        world.run(20s);
    }
    SUBCASE("the link does not take it: an arm at once") {
        world.wire->takes = false;
        world.order(arm());
        CHECK(world.results.size() == 1);
    }
    SUBCASE("the link does not take it: a mode after some tries") {
        world.wire->takes = false;
        world.order(mode(6));
        CHECK(world.results.empty());
        world.run(3s);
    }
    REQUIRE(world.results.size() == 1);
    CHECK(world.results[0].how == How::NotSent);
    CHECK(world.results[0].why != "");
    CHECK(world.results[0].sent == 0);
    world.wire->takes = true;
    world.run(20s);
    CHECK(world.vehicle.sent.empty());
}

TEST_CASE("the link does not take it for a moment: then it goes out, and counts once")
{
    CommandWorld world;
    world.wire->takes = false;
    world.order(mode(6));
    world.run(250ms);
    world.wire->takes = true;
    world.run(1s);
    REQUIRE(world.results.size() == 1);
    CHECK(world.results[0].how == How::Done);
    CHECK(world.results[0].sent == 1);
}

TEST_CASE("to arm or to disarm by force, or with a number that is not exactly 0 or 1, is never sent")
{
    CommandWorld world;
    Order order = arm();
    SUBCASE("by force, ArduPilot") { order.params[1] = 2989; }
    SUBCASE("by force, both") { order = disarm(); order.params[1] = 21196; }
    SUBCASE("a half: PX4 arms") { order.params[0] = 0.5f; }
    SUBCASE("two") { order.params[0] = 2; }
    SUBCASE("not a number: the simulator of ArduCopter ends") { order.params[0] = std::numeric_limits<float>::quiet_NaN(); }
    world.order(order);
    world.run(5s);
    REQUIRE(world.results.size() == 1);
    CHECK(world.results[0].how == How::NotSent);
    CHECK(world.vehicle.sent.empty());
}

TEST_CASE("the heartbeat is asked for while a command is open, and not after it")
{
    CommandWorld world;
    CHECK(world.vehicle.asked == 0);
    world.vehicle.loses = [](const auto &command) { return command.command == kMode; };
    world.order(mode(6, 1));
    CHECK(world.vehicle.asked == 1);
    world.run(1300ms);
    CHECK(world.vehicle.asked == 4);
    world.run(2s);
    REQUIRE(world.results.size() == 1);
    const int before = world.vehicle.asked;
    world.run(5s);
    CHECK(world.vehicle.asked == before);
}

TEST_CASE("who is told the result can order the next one")
{
    CommandWorld world;
    std::vector<How> told;
    world.sender->send(mode(6), [&](const auto &first) {
        told.push_back(first.how);
        world.sender->send(arm(), [&](const auto &second) { told.push_back(second.how); });
    });
    world.run(1s);
    REQUIRE(told.size() == 2);
    CHECK(told[0] == How::Done);
    CHECK(told[1] == How::Done);
    CHECK(world.vehicle.armed);
}

TEST_CASE("a refusal of the mode before comes after the new one was sent: it is not about the new one")
{
    SlowWorld world;
    world.vehicle.answers = {MAV_RESULT_FAILED};
    world.order(mode(3));
    world.run(150ms);
    SUBCASE("the new one arrives") {}
    SUBCASE("the new one is lost: it is sent again") {
        world.after(300ms, [&world]() { world.vehicle.loses = {}; });
        world.vehicle.loses = [](const auto &command) { return command.command == kMode; };
    }
    const bool lost = bool(world.vehicle.loses);
    world.order(mode(6, 5));
    world.run(20s);
    REQUIRE(world.results.size() == 2);
    CHECK(world.results[0].how == How::Replaced);
    CHECK(world.results[1].how == How::Done);
    CHECK(world.results[1].sent == (lost ? 2 : 1));
    CHECK(world.vehicle.mode == 6);
}

TEST_CASE("the late answer to a disarm says nothing about the arm that is on its way: unknown, and no second arm")
{
    SlowWorld world;
    world.vehicle.losesAcks = true;
    world.order(disarm());
    world.run(1s);
    REQUIRE(world.results.size() == 1);
    REQUIRE(world.results[0].how == How::Done);
    world.vehicle.there = 4s;                       // the arm is held up
    uint8_t answer = MAV_RESULT_ACCEPTED;
    SUBCASE("accepted") {}
    SUBCASE("refused") { answer = MAV_RESULT_FAILED; }
    world.order(arm());
    world.run(300ms);
    world.ack(kArm, answer);                        // to the disarm
    world.vehicle.there = 200ms;                    // the heartbeat is asked for in time
    world.run(1700ms);
    REQUIRE(world.results.size() == 2);
    CHECK(world.results[1].how == How::Unknown);
    CHECK(world.results[1].why != "");
    world.order(arm());
    REQUIRE(world.results.size() == 3);
    CHECK(world.results[2].how == How::NotSent);
    CHECK(world.arms() == 1);
}

TEST_CASE("the answer before is lost: only a second answer is surely to the new one")
{
    SlowWorld world;
    world.vehicle.losesAcks = true;
    world.vehicle.does = false;
    world.order(mode(3));
    world.run(100ms);
    world.vehicle.answers = {MAV_RESULT_ACCEPTED, MAV_RESULT_FAILED, MAV_RESULT_FAILED, MAV_RESULT_FAILED, MAV_RESULT_FAILED};
    world.after(150ms, [&world]() { world.vehicle.losesAcks = false; });
    world.order(mode(6, 5));
    world.run(20s);
    REQUIRE(world.results.size() == 2);
    CHECK(world.results[1].how == How::Refused);
    CHECK(world.results[1].sent == 2);
}

TEST_CASE("a copy that the link has made of an answer is not another answer")
{
    SlowWorld world;
    world.vehicle.losesAcks = true;
    world.order(disarm());
    world.run(500ms);
    mavlink_message_t message{};
    mavlink_command_ack_t values{};
    values.command = kArm;
    values.target_system = world.vehicle.station;
    values.target_component = world.vehicle.stationComponent;
    (void) mavlink_msg_command_ack_encode_status(1, 1, &world.vehicle.status, &message, &values);
    world.wire->handler->received(Vehicle::bytes(message));
    world.run(500ms);
    world.vehicle.there = 4s;
    world.order(arm());
    world.run(300ms);
    world.wire->handler->received(Vehicle::bytes(message));
    world.vehicle.there = 200ms;
    world.run(1700ms);
    REQUIRE(world.results.size() == 2);
    CHECK(world.results[1].how == How::Unknown);
    CHECK(!world.results[1].result);
}

TEST_CASE("an answer that is quicker than most is an answer, also right after another command")
{
    SlowWorld world;                                // what is measured is 400 ms
    world.vehicle.there = world.vehicle.back = 20ms;
    world.run(5s);
    world.order(disarm());
    world.run(500ms);
    world.vehicle.answers = {MAV_RESULT_FAILED, MAV_RESULT_FAILED, MAV_RESULT_FAILED};
    for (int i = 0; i < 3; ++i) {
        CAPTURE(i);
        world.results.clear();
        world.order(arm());
        world.run(500ms);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::Refused);
    }
}

TEST_CASE("the link has made two of a mode that was refused: its second refusal comes too soon to be about the new one")
{
    SlowWorld world;
    world.vehicle.answers = {MAV_RESULT_FAILED};
    world.order(mode(3));
    world.run(1s);
    REQUIRE(world.results.size() == 1);
    REQUIRE(world.results[0].how == How::Refused);
    world.vehicle.there = 1s;                       // the new one takes its time
    world.order(mode(6));
    world.vehicle.there = 200ms;
    world.run(100ms);
    world.ack(kMode, MAV_RESULT_FAILED);
    world.run(5s);
    REQUIRE(world.results.size() == 2);
    CHECK(world.results[1].how == How::Done);
}

TEST_CASE("the link has made two of an arm that was refused: its second refusal does not let a third arm go while the second is on its way")
{
    SlowWorld world;
    world.vehicle.answers = {MAV_RESULT_FAILED};
    world.order(arm());
    world.run(500ms);
    REQUIRE(world.results.size() == 1);
    REQUIRE(world.results[0].how == How::Refused);
    world.vehicle.there = 350ms;                    // within what is measured
    world.vehicle.back = 50ms;
    world.order(arm());
    world.vehicle.there = 50ms;                     // the questions for the heartbeat are quicker
    world.run(250ms);
    world.ack(kArm, MAV_RESULT_FAILED);             // when the one to the second arm could come, too
    world.beat(world.vehicle);                      // and it is not armed yet
    world.run(20ms);
    world.order(arm());
    world.run(3s);
    CHECK(world.arms() == 2);
    REQUIRE(world.results.size() == 3);
    CHECK(world.results[1].how == How::NotSent);    // the third
    CHECK(world.results[2].how == How::Done);       // the second: the vehicle shows it
    CHECK(world.vehicle.armed);
}

TEST_CASE("the same, and then no heartbeat comes: unknown, and no third arm")
{
    SlowWorld world;
    world.vehicle.answers = {MAV_RESULT_FAILED};
    world.order(arm());
    world.run(500ms);
    REQUIRE(world.results.size() == 1);
    world.vehicle.beats = false;
    world.vehicle.loses = isArmOrDisarm;
    world.order(arm());
    world.run(250ms);
    world.ack(kArm, MAV_RESULT_FAILED);
    world.run(1600ms);
    REQUIRE(world.results.size() == 2);
    CHECK(world.results[1].how == How::Unknown);
    world.order(arm());
    REQUIRE(world.results.size() == 3);
    CHECK(world.results[2].how == How::NotSent);
    CHECK(world.arms() == 2);
}

TEST_CASE("an answer that has not come for long is not waited for any more")
{
    SlowWorld world;
    world.vehicle.losesAcks = true;
    world.order(mode(9));
    world.run(10s);
    REQUIRE(world.results.size() == 1);
    world.vehicle.losesAcks = false;
    world.vehicle.answers = {MAV_RESULT_FAILED};
    world.order(mode(3));
    world.run(5s);
    REQUIRE(world.results.size() == 2);
    CHECK(world.results[1].how == How::Refused);
    CHECK(world.results[1].sent == 1);
}

TEST_CASE("the link has made two of the disarm: its second answer does not allow a second arm")
{
    SlowWorld world;
    world.order(disarm());
    world.run(1s);
    REQUIRE(world.results.size() == 1);
    world.vehicle.there = 4s;
    std::chrono::milliseconds when{};
    SUBCASE("soon") { when = 100ms; }
    SUBCASE("when the one to the arm could come, too") { when = 450ms; }
    world.order(arm());
    world.vehicle.there = 200ms;
    world.run(when);
    world.ack(kArm, MAV_RESULT_ACCEPTED);
    world.run(2s);
    REQUIRE(world.results.size() == 2);
    CHECK(world.results[1].how == How::Unknown);
    world.order(arm());
    REQUIRE(world.results.size() == 3);
    CHECK(world.results[2].how == How::NotSent);
    CHECK(world.arms() == 1);
}

TEST_CASE("to disarm and what is urgent does not wait for its turn")
{
    CommandWorld world;
    world.vehicle.losesAcks = true;
    world.vehicle.armed = true;
    world.run(1s);
    for (uint16_t number = 0; number < 5; ++number) {
        world.order({.systemId = 1, .command = uint16_t(MAV_CMD_DO_SET_SERVO + number), .most = 1});
    }
    REQUIRE(world.vehicle.sent.size() == 4);
    world.order(disarm());
    CHECK(world.count(kArm) == 1);
    Order rtl = mode(6, 5);
    rtl.urgent = true;
    world.order(rtl);
    CHECK(world.count(kMode) == 1);
    world.run(600ms);
    REQUIRE(world.results.size() == 2);
    CHECK(world.results[0].how == How::Done);
    CHECK(world.results[1].how == How::Done);
    CHECK(world.vehicle.sent.size() == 6);          // the fifth still waits
}

TEST_CASE("an ordinary mode waits, and an urgent one that replaces it goes out at once")
{
    CommandWorld world;
    world.vehicle.losesAcks = true;
    for (uint16_t number = 0; number < 4; ++number) {
        world.order({.systemId = 1, .command = uint16_t(MAV_CMD_DO_SET_SERVO + number), .most = 1});
    }
    world.order(mode(5));
    CHECK(world.count(kMode) == 0);
    Order rtl = mode(6, 5);
    rtl.urgent = true;
    world.order(rtl);
    REQUIRE(world.count(kMode) == 1);
    CHECK(world.vehicle.sent.back().param2 == 6);
}

TEST_CASE("a message that was asked for: done when it comes. The answers to our questions for the heartbeat are not about it")
{
    CommandWorld world;
    world.vehicle.answersQuestions = true;
    world.vehicle.loses = [](const auto &command) {
        return command.command == kMode
            || (command.command == MAV_CMD_REQUEST_MESSAGE && command.param1 == float(MAVLINK_MSG_ID_AUTOPILOT_VERSION));
    };
    world.order({.systemId = 1, .command = MAV_CMD_REQUEST_MESSAGE, .params = {float(MAVLINK_MSG_ID_AUTOPILOT_VERSION)}, .most = 3});
    world.order(mode(6));
    world.run(1s);
    CHECK(world.results.empty());
    SUBCASE("it comes") {
        world.speak([&](mavlink_message_t &message) {
            const mavlink_autopilot_version_t values{};
            (void) mavlink_msg_autopilot_version_encode_status(1, 1, &world.vehicle.status, &message, &values);
        });
        world.run(20ms);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::Done);
    }
    SUBCASE("it never comes") {
        world.run(30s);
        REQUIRE(world.results.size() == 2);
        CHECK(std::ranges::count(world.results, How::Unknown, &dh::CommandSender::Result::how) == 1);
        CHECK(std::ranges::count(world.results, How::Done, &dh::CommandSender::Result::how) == 0);
    }
}

TEST_CASE("one of many messages with the same number was asked for: another one of them is not the answer")
{
    CommandWorld world;
    Order order{.systemId = 1, .command = MAV_CMD_REQUEST_MESSAGE, .params = {float(MAVLINK_MSG_ID_AVAILABLE_MODES), 3}, .most = 3};
    const auto comes = [&world](uint8_t index) {
        world.speak([&](mavlink_message_t &message) {
            mavlink_available_modes_t values{};
            values.mode_index = index;
            (void) mavlink_msg_available_modes_encode_status(1, 1, &world.vehicle.status, &message, &values);
        });
        world.run(50ms);
    };
    SUBCASE("who asks says which one it is") {
        order.isAnswer = [](const mavlink_message_t &message) { return mavlink_msg_available_modes_get_mode_index(&message) == 3; };
        world.order(order);
        comes(2);
        CHECK(world.results.empty());
        comes(3);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::Done);
    }
    SUBCASE("who does not say it is not served") {
        world.order(order);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0].how == How::NotSent);
    }
}

TEST_CASE("something long is ordered again after a lost one: when it is in progress it is not sent again")
{
    CommandWorld world;
    const Order order{.systemId = 1, .command = MAV_CMD_PREFLIGHT_CALIBRATION, .params = {1}, .most = 3, .newest = true};
    world.vehicle.loses = [](const auto &command) { return command.command == MAV_CMD_PREFLIGHT_CALIBRATION; };
    world.order(order);
    world.run(500ms);
    world.vehicle.loses = {};
    world.vehicle.answers = {MAV_RESULT_IN_PROGRESS};
    world.order(order);
    world.run(4s);
    CHECK(world.count(MAV_CMD_PREFLIGHT_CALIBRATION) == 2);         // the lost one, and this one once
    CHECK(world.results.size() == 1);
    world.run(20s);
    CHECK(world.count(MAV_CMD_PREFLIGHT_CALIBRATION) == 2);
    REQUIRE(world.results.size() == 2);
    CHECK(world.results[1].how == How::Unknown);
}

TEST_CASE("to disarm while an arm is open goes out only when who orders it says that it is the newest")
{
    CommandWorld world;
    world.vehicle.loses = isArmOrDisarm;
    world.order(arm());
    Order order = disarm();
    SUBCASE("not said") { order.newest = false; }
    SUBCASE("said") {}
    world.order(order);
    REQUIRE(world.results.size() == 1);
    CHECK(world.results[0].how == (order.newest ? How::Replaced : How::NotSent));
    CHECK(world.count(kArm) == (order.newest ? 2 : 1));
}

TEST_CASE("the link closes while a command is sent, and who hears of it orders the next one at once")
{
    for (int in = 1; in <= 6; ++in) {               // the command, a question for the heartbeat, a repetition...
        CAPTURE(in);
        BreakingWorld world;
        world.in = in;
        world.then = [&world]() { world.sender->send(mode(9), world.done); };
        world.sender->send(mode(6), world.done);
        world.run(20s);
        CHECK(!world.then);
        CHECK(world.told.size() == 2);
    }
}

TEST_CASE("the sender ends while it is at work: in the answer, or because the link has closed")
{
    SUBCASE("told at once") {
        CommandWorld world;
        Order order = arm();
        order.params[1] = 21196;
        world.sender->send(order, [&world](const auto &) { world.sender.reset(); });
        CHECK(!world.sender);
    }
    SUBCASE("told in a tick, and others are open") {
        CommandWorld world;
        int told = 0;
        for (const uint16_t number : {uint16_t(MAV_CMD_DO_SET_SERVO), uint16_t(MAV_CMD_DO_SET_RELAY)}) {
            world.sender->send({.systemId = 1, .command = number}, [&](const auto &) { ++told; world.sender.reset(); });
        }
        world.run(1s);
        CHECK(!world.sender);
        CHECK(told == 1);
    }
    for (int in = 1; in <= 6; ++in) {
        CAPTURE(in);
        BreakingWorld world;
        world.in = in;
        world.then = [&world]() { world.sender.reset(); };
        world.sender->send(mode(6), world.done);
        world.run(20s);
        CHECK(!world.sender);
        CHECK(world.told.empty());
    }
}

TEST_CASE("a bad link: a third is lost and much comes twice. Never a false word, and the vehicle is never armed twice by one order")
{
    // The same numbers in each run
    uint32_t number = 12345;
    const auto chance = [&number](uint32_t percent) { number = number * 1664525 + 1013904223; return (number >> 16) % 100 < percent; };
    CommandWorld world;
    world.vehicle.there = world.vehicle.back = 100ms;
    world.vehicle.loses = [&](const mavlink_command_long_t &command) {
        if (command.command != MAV_CMD_REQUEST_MESSAGE && chance(30)) {
            world.after(130ms, [&world, command]() { world.got(command); });    // the copy of the link
        }
        world.vehicle.losesAcks = chance(33);
        return chance(33);
    };
    int done = 0;
    for (int i = 0; i < 100; ++i) {
        CAPTURE(i);
        const size_t before = world.results.size();
        const bool wasArmed = world.vehicle.armed;
        const uint32_t next = 10 + uint32_t(i);
        const bool aMode = i % 2 == 0;
        world.vehicle.sent.clear();
        world.order(aMode ? mode(next) : wasArmed ? disarm() : arm());
        for (int waited = 0; world.results.size() == before && waited < 6000; ++waited) {
            world.run(10ms);
        }
        REQUIRE(world.results.size() == before + 1);
        const How how = world.results.back().how;
        const bool so = aMode ? world.vehicle.mode == next : world.vehicle.armed != wasArmed;
        if (how == How::Done) {
            CHECK(so);
            ++done;
        }
        if (how == How::NotDone || how == How::Refused) {
            CHECK(!so);
        }
        if (!aMode && !wasArmed) {
            CHECK(world.count(kArm) <= 1);
        }
        world.run(500ms);
    }
    CHECK(done >= 60);
}

TEST_SUITE_END();
