#include <doctest.h>

#include <set>

#include "Fake.h"
#include "RoundTrip.h"

using namespace fake;

namespace {

struct TripWorld : World
{
    std::shared_ptr<Wire> wire;
    Vehicle vehicle;
    dh::RoundTrip trip{engine, [this]() { return now; }};
    std::vector<int64_t> asked;             ///< the numbers of the questions, in their order
    bool beats = true;

    TripWorld()
    {
        wire = link().first;
        wire->handler->received(vehicle.heartbeat());
    }
    void run(std::chrono::milliseconds time)
    {
        for (auto passed = 0ms; passed < time; passed += 100ms) {
            now += 100ms;
            if (beats && passed % 1000ms == 0ms) {
                wire->handler->received(vehicle.heartbeat());
            }
            engine.tick();
            trip.tick();
            for (const mavlink_message_t &message : wire->takeSent()) {
                if (message.msgid == MAVLINK_MSG_ID_TIMESYNC) {
                    CHECK(mavlink_msg_timesync_get_tc1(&message) == 0);
                    asked.push_back(mavlink_msg_timesync_get_ts1(&message));
                }
            }
        }
    }
    void answer(int64_t question, int64_t time = 5, uint8_t station = 255, uint8_t system = 1)
    {
        mavlink_timesync_t values{};
        values.tc1 = time;
        values.ts1 = question;
        values.target_system = station;
        values.target_component = MAV_COMP_ID_MISSIONPLANNER;
        mavlink_message_t message{};
        (void) mavlink_msg_timesync_encode_status(system, MAV_COMP_ID_AUTOPILOT1, &vehicle.status, &message, &values);
        wire->handler->received(Vehicle::bytes(message));
    }
    /// The first questions are answered after this time
    void measures(std::chrono::milliseconds time)
    {
        trip.begin(1);
        run(100ms);
        REQUIRE(!asked.empty());
        run(time);
        answer(asked.front());
    }
};

} // namespace

TEST_CASE("round trip: how long to wait follows from it, not less than 1.5 s and not more than 6 s")
{
    struct { std::chrono::milliseconds trip, wait; bool slow; } const cases[] = {
        {200ms, 1500ms, false}, {700ms, 1500ms, false}, {1000ms, 2000ms, false}, {2000ms, 4000ms, false}, {3000ms, 6000ms, false}, {5000ms, 6000ms, true}};
    for (const auto &one : cases) {
        CAPTURE(one.trip.count());
        TripWorld world;
        world.measures(one.trip);
        CHECK(world.trip.measured(1) == one.trip);
        CHECK(world.trip.wait(1) == one.wait);
        CHECK(world.trip.wait(1, 3) == one.wait);       // it is known: no guessing
        CHECK(world.trip.slow(1) == one.slow);
    }
}

TEST_CASE("round trip: without an answer the wait gets twice as long every time, up to 6 s")
{
    TripWorld world;
    world.trip.begin(1);
    world.run(20s);
    CHECK(!world.trip.measured(1));
    CHECK(!world.trip.slow(1));
    CHECK(world.trip.wait(1) == 1500ms);
    CHECK(world.trip.wait(1, 1) == 3000ms);
    CHECK(world.trip.wait(1, 2) == 6000ms);
    CHECK(world.trip.wait(1, 3) == 6000ms);
    CHECK(world.trip.wait(1, 1000) == 6000ms);
    CHECK(world.trip.wait(7) == 1500ms);                // nobody has ever heard of this one
}

TEST_CASE("round trip: three questions at the beginning, then one every 2 s, and none after the end. Never the same twice")
{
    TripWorld world;
    world.run(5s);
    CHECK(world.asked.empty());
    world.trip.begin(1);
    world.run(100ms);
    CHECK(world.asked.size() == 3);
    world.run(10s);
    CHECK(world.asked.size() == 8);
    world.trip.begin(1);                    // another one asks the same vehicle
    world.trip.end(1);
    world.run(2s);
    CHECK(world.asked.size() > 8);
    world.trip.end(1);
    const size_t before = world.asked.size();
    world.run(10s);
    CHECK(world.asked.size() == before);
    CHECK(std::set<int64_t>(world.asked.begin(), world.asked.end()).size() == before);
    CHECK(std::count(world.asked.begin(), world.asked.end(), 0) == 0);
}

TEST_CASE("round trip: the greatest of the last five answers counts")
{
    TripWorld world;
    world.measures(2s);
    REQUIRE(world.trip.measured(1) == 2000ms);
    for (int i = 1; i <= 5; ++i) {
        CAPTURE(i);
        const size_t before = world.asked.size();
        while (world.asked.size() == before) {
            world.run(100ms);
        }
        world.run(200ms);
        world.answer(world.asked.back());
        CHECK(world.trip.measured(1) == (i < 5 ? 2000ms : 200ms));
    }
}

TEST_CASE("round trip: a copy, a late answer and one that is not ours do not count")
{
    TripWorld world;
    world.trip.begin(1);
    world.run(100ms);
    REQUIRE(world.asked.size() == 3);
    SUBCASE("a copy") {
        world.run(200ms);
        world.answer(world.asked[0]);
        world.run(3s);
        world.answer(world.asked[0]);
        CHECK(world.trip.measured(1) == 200ms);
    }
    SUBCASE("late") {
        world.run(10500ms);
        world.answer(world.asked[0]);
        CHECK(!world.trip.measured(1));
    }
    SUBCASE("to a question that we have not asked") {
        world.answer(12345);
        CHECK(!world.trip.measured(1));
    }
    SUBCASE("to another station") {
        world.answer(world.asked[0], 5, 240);
        CHECK(!world.trip.measured(1));
    }
    SUBCASE("a question of the vehicle to us") {
        world.answer(world.asked[0], 0);
        CHECK(!world.trip.measured(1));
    }
    SUBCASE("of another vehicle") {
        Vehicle other;
        other.systemId = 2;
        world.wire->handler->received(other.heartbeat());
        world.answer(world.asked[0], 5, 255, 2);
        CHECK(!world.trip.measured(1));
        CHECK(!world.trip.measured(2));
    }
    SUBCASE("without a target, as older ones answer") {
        world.answer(world.asked[0], 5, 0);
        CHECK(world.trip.measured(1));
    }
}

TEST_CASE("round trip: what was measured is forgotten when the vehicle is lost, and measured again when it is back")
{
    TripWorld world;
    world.measures(2s);
    REQUIRE(world.trip.measured(1) == 2000ms);
    const int64_t old = world.asked.back();
    world.beats = false;
    world.run(5s);
    CHECK(!world.trip.measured(1));
    world.beats = true;
    const size_t before = world.asked.size();
    world.run(200ms);
    CHECK(world.asked.size() >= before + 3);
    world.answer(old);
    CHECK(!world.trip.measured(1));
    world.answer(world.asked.back());
    CHECK(world.trip.measured(1));
}
