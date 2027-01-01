#include <doctest.h>

#include "FakeMission.h"

using namespace fake;
using State = dh::Missions::State;
using Counted = dh::Missions::Counted;
using Reason = dh::Missions::Cause::Reason;

// Missions::count(): how many items a part has, for who looks now and then whether it is still there (#291)

namespace {

constexpr uint8_t kArduPilot = MAV_AUTOPILOT_ARDUPILOTMEGA, kPx4 = MAV_AUTOPILOT_PX4;
constexpr uint8_t kBoth[] = {kArduPilot, kPx4};

struct CountWorld : MissionWorld
{
    std::vector<Counted> counted;

    using MissionWorld::MissionWorld;
    void begin(Part part) { missions.count(1, part, [this](const Counted &one) { counted.push_back(one); }); }
    /// Until it has an answer
    Counted count(Part part, std::chrono::seconds most = 120s)
    {
        const size_t before = counted.size();
        begin(part);
        for (auto passed = 0ms; passed < most && counted.size() == before; passed += 100ms) {
            step();
        }
        REQUIRE(counted.size() == before + 1);
        const Counted result = counted.back();
        run(500ms + each);
        CHECK(counted.size() == before + 1);        // once
        return result;
    }
    void forget()
    {
        vehicle.lists.clear();
        vehicle.reads.clear();
        vehicle.acks.clear();
        vehicle.counts.clear();
    }
    /// What status() and plan() say of all three parts
    std::string says() const
    {
        std::string all;
        for (const Part part : kParts) {
            const auto one = status(part);
            all += std::to_string(int(one.state)) + "," + std::to_string(one.count) + "," + std::to_string(one.lists) + "," + std::to_string(one.reads)
                + "," + std::to_string(one.progress) + "," + one.why + "," + std::to_string(one.id.value_or(0)) + "," + std::to_string(missions.plan(1)[part].size()) + ";";
        }
        return all + std::to_string(missions.warnings(1).size());
    }
};

bool isCountOf(const mavlink_message_t &message, Part part)
{
    return message.msgid == MAVLINK_MSG_ID_MISSION_COUNT && Part(mavlink_msg_mission_count_get_mission_type(&message)) == part;
}

} // namespace

TEST_SUITE_BEGIN("missions");

TEST_CASE("counting: one question, one answer and no item. The vehicle is told that it was the end, and status() and plan() say what they said")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        CountWorld world(MissionVehicle(autopilot, 12, 5, 3));
        world.load();
        REQUIRE(world.allRight());
        const std::string before = world.says();
        world.forget();

        const Counted fence = world.count(Part::Fence);
        CHECK(fence.part == Part::Fence);
        CHECK(fence.count == 5);
        CHECK_FALSE(fence.gaveWay);
        CHECK(fence.why.empty());
        CHECK(fence.cause.reason == Reason::None);
        CHECK(fence.id.has_value() == (autopilot == kPx4));
        if (autopilot == kPx4) {
            CHECK(fence.id == world.status(Part::Fence).id);
        }
        CHECK(world.vehicle.lists == std::vector<Part>{Part::Fence});
        CHECK(world.vehicle.reads.empty());
        CHECK(world.vehicle.acks == std::vector<std::pair<Part, int>>{{Part::Fence, 0}});
        CHECK(world.vehicle.counts.empty());        // nothing was written to it
        CHECK(world.says() == before);

        // As the vehicle counts: ArduPilot has the home position in the mission
        CHECK(world.count(Part::Mission).count == (autopilot == kArduPilot ? 13 : 12));
        CHECK(world.count(Part::Rally).count == 3);
        CHECK(world.says() == before);
        CHECK(world.vehicle.reads.empty());
    }
}

TEST_CASE("counting: of a vehicle whose plan was never read, and of a part that is empty")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        CountWorld world(MissionVehicle(autopilot, 4, 0, 2));
        const std::string before = world.says();
        const Counted fence = world.count(Part::Fence);
        CHECK(fence.count == 0);
        CHECK(fence.why.empty());
        CHECK(world.count(Part::Rally).count == 2);
        CHECK(world.status(Part::Fence).state == State::None);
        CHECK(world.says() == before);
        CHECK(world.vehicle.reads.empty());
    }
}

TEST_CASE("counting: the answer is lost. It is asked again, and nothing else")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        CountWorld world(MissionVehicle(autopilot, 6, 5, 0));
        int lost = 2;
        world.toApp = [&](const mavlink_message_t &message) { return isCountOf(message, Part::Fence) && lost-- > 0 ? 0 : 1; };
        const Counted fence = world.count(Part::Fence);
        CHECK(fence.count == 5);
        // PX4 says its count again by itself when no question about an item follows; ArduPilot has to be asked again
        CHECK(world.vehicle.lists == std::vector<Part>(autopilot == kArduPilot ? 3 : 1, Part::Fence));
        CHECK(lost <= 0);
        CHECK(world.vehicle.reads.empty());
    }
}

TEST_CASE("counting: the vehicle does not answer. That is said, with its reason, and status() says what it said")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        CountWorld world(MissionVehicle(autopilot, 6, 5, 0));
        world.load();
        REQUIRE(world.allRight());
        const std::string before = world.says();
        world.vehicle.answers = false;
        const Counted fence = world.count(Part::Fence);
        CHECK_FALSE(fence.count.has_value());
        CHECK_FALSE(fence.gaveWay);
        CHECK_FALSE(fence.why.empty());
        CHECK(fence.cause.reason == Reason::NoAnswer);
        CHECK(world.says() == before);
        world.vehicle.answers = true;
        CHECK(world.count(Part::Fence).count == 5);     // and nothing is left over of it
    }
}

TEST_CASE("counting: a vehicle that was never heard")
{
    CountWorld world(MissionVehicle(kArduPilot, 1));
    std::optional<Counted> result;
    world.missions.count(9, Part::Fence, [&](const Counted &one) { result = one; });
    world.run(200ms);
    REQUIRE(result);
    CHECK_FALSE(result->count.has_value());
    CHECK(result->cause.reason == Reason::NeverHeard);
    CHECK_FALSE(result->why.empty());
}

TEST_CASE("counting waits for a transfer that is going on, and does not disturb it")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        CountWorld world(MissionVehicle(autopilot, 30, 5, 3));
        world.each = 100ms;
        world.missions.load(1);
        world.run(500ms);
        REQUIRE(world.loading());
        world.begin(Part::Fence);
        for (int i = 0; i < 3000 && world.counted.empty(); ++i) {
            world.step();
        }
        REQUIRE(world.counted.size() == 1);
        CHECK(world.counted[0].count == 5);
        CHECK_FALSE(world.counted[0].gaveWay);
        CHECK(world.allRight());
        // The whole reading, and after it the one question
        CHECK(world.vehicle.lists == std::vector<Part>{Part::Mission, Part::Fence, Part::Rally, Part::Fence});
    }
}

TEST_CASE("counting gives way: what the pilot asks for meanwhile comes first, also when the question is on its way")
{
    for (const uint8_t autopilot : kBoth) {
        for (const bool onItsWay : {false, true}) {
            CAPTURE(int(autopilot));
            CAPTURE(onItsWay);
            CountWorld world(MissionVehicle(autopilot, 6, 5, 3));
            world.load();
            REQUIRE(world.allRight());
            world.forget();
            world.each = 300ms;
            world.begin(Part::Fence);
            if (onItsWay) {
                for (int i = 0; i < 50 && world.vehicle.lists.empty(); ++i) {
                    world.step();                       // the vehicle has the question, and its answer is not here yet
                }
                REQUIRE(world.vehicle.lists == std::vector<Part>{Part::Fence});
                REQUIRE(world.counted.empty());
            }
            const auto read = world.load({Part::Rally});
            REQUIRE(read.size() == 1);
            CHECK(read[0].status.state == State::Complete);
            REQUIRE(world.counted.size() == 1);
            CHECK(world.counted[0].gaveWay);
            CHECK_FALSE(world.counted[0].count.has_value());
            CHECK(world.counted[0].why.empty());
            world.run(3s);
            CHECK(world.counted.size() == 1);           // the late answer is nobody's
            CHECK(world.allRight());
            CHECK(world.vehicle.reads.size() == 3);     // only the rally points were read
            // The vehicle is told that the counting is over: else PX4 waits for questions about the geofence, and refuses the next part
            CHECK(std::count(world.vehicle.lists.begin(), world.vehicle.lists.end(), Part::Rally) == 1);
            if (onItsWay) {
                REQUIRE_FALSE(world.vehicle.acks.empty());
                CHECK(world.vehicle.acks.front() == std::pair<Part, int>(Part::Fence, 0));
            }
            CHECK(world.count(Part::Fence).count == 5); // and who asks again later hears it
        }
    }
}

TEST_CASE("counting gives way to an upload, to a clearing and to the check before arming, and one that waits behind another too")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        CountWorld world(MissionVehicle(autopilot, 6, 5, 3));
        world.load();
        REQUIRE(world.allRight());
        dh::MissionPlan plan = world.missions.plan(1);

        world.begin(Part::Fence);
        world.begin(Part::Rally);                       // waits behind the first one
        const auto uploaded = world.upload(plan, {Part::Rally});
        REQUIRE(uploaded.size() == 1);
        CHECK_MESSAGE(uploaded[0].uploaded(), uploaded[0].why);
        REQUIRE(world.counted.size() == 2);
        CHECK(world.counted[0].gaveWay);
        CHECK(world.counted[1].gaveWay);

        world.counted.clear();
        world.begin(Part::Fence);
        std::optional<dh::Missions::Checked> checked;
        world.missions.checkBeforeArm(1, [&](const auto &result) { checked = result; });
        for (int i = 0; i < 3000 && !checked; ++i) {
            world.step();
        }
        REQUIRE(checked);
        REQUIRE(world.counted.size() == 1);
        CHECK(world.counted[0].gaveWay);

        world.counted.clear();
        world.begin(Part::Fence);
        std::optional<std::vector<dh::Missions::Uploaded>> cleared;
        world.missions.clear(1, {Part::Rally}, [&](const auto &all) { cleared = all; });
        for (int i = 0; i < 3000 && !cleared; ++i) {
            world.step();
        }
        REQUIRE(cleared);
        REQUIRE(world.counted.size() == 1);
        CHECK(world.counted[0].gaveWay);
        world.run(1s);
        CHECK(world.count(Part::Rally).count == 0);
        CHECK(world.count(Part::Fence).count == 5);
    }
}

TEST_CASE("counting does not make the check before arming read a PX4 whose plan has not changed")
{
    for (const bool onItsWay : {false, true}) {
        CAPTURE(onItsWay);
        CountWorld world(MissionVehicle(kPx4, 6, 5, 3));
        world.vehicle.saysCurrent = true;
        world.load();
        REQUIRE(world.allRight());
        world.each = 300ms;
        world.run(3s);                                  // MISSION_CURRENT with the ids is here
        const auto check = [&]() {
            std::optional<dh::Missions::Checked> checked;
            const auto began = world.now;
            world.missions.checkBeforeArm(1, [&](const auto &result) { checked = result; });
            for (int i = 0; i < 3000 && !checked; ++i) {
                world.step();
            }
            REQUIRE(checked);
            return world.now - began;
        };
        world.forget();
        const auto alone = check();
        REQUIRE(world.vehicle.lists.empty());           // the ids are the same: nothing is asked
        REQUIRE(alone <= 200ms);

        world.begin(Part::Fence);
        if (onItsWay) {
            for (int i = 0; i < 50 && world.vehicle.lists.empty(); ++i) {
                world.step();
            }
            REQUIRE(world.vehicle.lists == std::vector<Part>{Part::Fence});
            REQUIRE(world.counted.empty());
        }
        world.forget();
        CHECK(check() <= 200ms);
        REQUIRE(world.counted.size() == 1);
        CHECK(world.counted[0].gaveWay);
        world.run(3s);
        CHECK(world.vehicle.lists.empty());             // no part was asked for because of it
        CHECK(world.vehicle.reads.empty());
        CHECK(world.allRight());
        // Nothing is going on any more: the link is not measured for nobody
        world.run(30s);
        const int questions = world.vehicle.questions;
        world.run(60s);
        CHECK(world.vehicle.questions == questions);
        CHECK(world.count(Part::Fence).count == 5);
    }
}

TEST_CASE("counting gives way to a second 'read everything' while the first one is still going on")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        CountWorld world(MissionVehicle(autopilot, 30, 5, 3));
        world.each = 100ms;
        world.missions.load(1);
        world.run(500ms);
        REQUIRE(world.loading());
        world.begin(Part::Fence);                       // waits behind the reading
        world.run(200ms);
        REQUIRE(world.counted.empty());
        world.missions.load(1);
        world.run(100ms);
        REQUIRE(world.counted.size() == 1);
        CHECK(world.counted[0].gaveWay);
        for (int i = 0; i < 3000 && world.loading(); ++i) {
            world.step();
        }
        CHECK(world.allRight());
        CHECK(world.counted.size() == 1);
    }
}

TEST_CASE("counting: as long as the question has not gone out, a count is not its answer, and giving way tells the vehicle nothing")
{
    for (const uint8_t autopilot : kBoth) {
        for (const bool givesWay : {false, true}) {
            CAPTURE(int(autopilot));
            CAPTURE(givesWay);
            CountWorld world(MissionVehicle(autopilot, 6, 5, 3));
            world.load();
            REQUIRE(world.allRight());
            world.forget();
            world.wire->takes = false;                  // the link takes nothing now: the question waits
            world.begin(Part::Fence);
            world.run(1s);
            REQUIRE(world.vehicle.lists.empty());
            REQUIRE(world.counted.empty());
            if (givesWay) {
                world.wire->takes = true;
                const auto read = world.load({Part::Rally});
                REQUIRE(read.size() == 1);
                REQUIRE(world.counted.size() == 1);
                CHECK(world.counted[0].gaveWay);
                // No reading of the geofence was begun, so none is ended: only the one of the rally points
                CHECK(world.vehicle.acks == std::vector<std::pair<Part, int>>{{Part::Rally, 0}});
                continue;
            }
            // Left over from a reading of somebody else, or of before
            mavlink_message_t stale{};
            mavlink_mission_count_t values{};
            values.count = 99;
            values.mission_type = uint8_t(Part::Fence);
            values.target_system = world.engine.config().systemId;
            values.target_component = world.engine.config().componentId;
            (void) mavlink_msg_mission_count_encode(1, MAV_COMP_ID_AUTOPILOT1, &stale, &values);
            world.wire->handler->received(Vehicle::bytes(stale), 1);
            world.run(200ms);
            CHECK(world.counted.empty());
            world.wire->takes = true;
            for (int i = 0; i < 600 && world.counted.empty(); ++i) {
                world.step();
            }
            REQUIRE(world.counted.size() == 1);
            CHECK(world.counted[0].count == 5);
        }
    }
}

TEST_CASE("counting: the vehicle is lost meanwhile. It ends with the reason, and nothing is read because of it")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        CountWorld world(MissionVehicle(autopilot, 6, 5, 3));
        world.beats = false;
        world.vehicle.answers = false;
        world.toApp = [](const auto &) { return 0; };
        world.begin(Part::Fence);
        for (int i = 0; i < 200 && world.counted.empty(); ++i) {
            world.step();
        }
        REQUIRE(world.counted.size() == 1);
        CHECK_FALSE(world.counted[0].count.has_value());
        CHECK_FALSE(world.counted[0].gaveWay);
        CHECK_FALSE(world.counted[0].why.empty());
        CHECK(world.counted[0].cause.reason != Reason::None);
        // It is back, and nothing was ever read: nothing is read by itself
        world.vehicle.answers = true;
        world.beats = true;
        world.toApp = [](const auto &) { return 1; };
        world.forget();
        world.run(20s);
        CHECK(world.vehicle.reads.empty());
        CHECK(world.status(Part::Fence).state == State::None);
    }
}

TEST_SUITE_END();

// The check before arming of ArduPilot reads all three parts: it has no ids to compare. On a slow link that is some seconds
// before every arming. Owner's decision (2027-01-01, #137): a part that was read whole a moment ago is only counted

namespace {

struct ArmCheckWorld : CountWorld
{
    using CountWorld::CountWorld;
    std::optional<dh::Missions::Checked> checked;
    /// How long the check before arming takes
    std::chrono::milliseconds check()
    {
        checked.reset();
        forget();
        const auto began = now;
        missions.checkBeforeArm(1, [this](const auto &result) { checked = result; });
        for (int i = 0; i < 3000 && !checked; ++i) {
            step();
        }
        REQUIRE(checked);
        INFO(checked->why);
        return std::chrono::duration_cast<std::chrono::milliseconds>(now - began);
    }
    int readsOf(Part part) const { return int(std::count_if(vehicle.reads.begin(), vehicle.reads.end(), [part](const auto &one) { return one.first == part; })); }
};

} // namespace

TEST_CASE("the check before arming: an ArduPilot whose plan was read a moment ago is counted, not read")
{
    ArmCheckWorld world(MissionVehicle(kArduPilot, 6, 5, 3));
    world.load();
    REQUIRE(world.allRight());
    world.each = 300ms;
    world.run(31s);
    (void) world.check();                               // read whole, as the comparison
    const dh::Missions::Checked whole = *world.checked;
    REQUIRE(world.readsOf(Part::Fence) == 5);
    world.each = 300ms;

    const auto took = world.check();
    CHECK(world.checked->ok == whole.ok);               // it says what a whole reading says
    CHECK(world.checked->why == whole.why);
    CHECK(world.vehicle.reads.empty());                 // no item was asked for
    CHECK(world.vehicle.lists == std::vector<Part>{Part::Mission, Part::Fence, Part::Rally});
    CHECK(world.vehicle.acks.size() == 3);              // the vehicle is told each time that the reading has ended
    CHECK(took <= 2500ms);                              // three questions and their answers, 300 ms each way
    for (const Part part : kParts) {                    // what is known of the plan is what it was
        CHECK(world.status(part).state == State::Complete);
    }
    CHECK(world.status(Part::Mission).count == 6);
    CHECK(world.missions.plan(1)[Part::Fence].size() == 5);

    // Counting does not make it newer: half a minute after it was read, it is read again
    world.each = 0ms;
    world.run(31s);
    (void) world.check();
    CHECK(world.checked->why == whole.why);
    CHECK(world.readsOf(Part::Mission) == 7);
    CHECK(world.readsOf(Part::Fence) == 5);
    CHECK(world.readsOf(Part::Rally) == 3);
}

TEST_CASE("the check before arming: a part that has another number of items is read, the others are only counted")
{
    ArmCheckWorld world(MissionVehicle(kArduPilot, 6, 5, 3));
    world.load();
    REQUIRE(world.allRight());
    world.vehicle.has[Part::Fence] = polygon(4);        // somebody else has uploaded another fence
    (void) world.check();
    CHECK(world.readsOf(Part::Mission) == 0);
    CHECK(world.readsOf(Part::Fence) == 4);
    CHECK(world.readsOf(Part::Rally) == 0);
    CHECK(world.status(Part::Fence).count == 4);
    CHECK(world.missions.plan(1)[Part::Fence].size() == 4);

    // A part that is gone, or that is there now, is another number too
    world.vehicle.has[Part::Rally].clear();
    (void) world.check();
    CHECK(world.readsOf(Part::Fence) == 0);
    CHECK(world.status(Part::Rally).count == 0);
    CHECK(world.missions.plan(1)[Part::Rally].empty());
}

TEST_CASE("the check before arming: a part that was not read whole, or whose reading is outdated, is read")
{
    ArmCheckWorld world(MissionVehicle(kArduPilot, 6, 5, 3));
    (void) world.check();                               // never read
    CHECK(world.readsOf(Part::Mission) == 7);
    CHECK(world.readsOf(Part::Fence) == 5);
    CHECK(world.readsOf(Part::Rally) == 3);
    (void) world.check();                               // and that reading counts
    CHECK(world.vehicle.reads.empty());
}

TEST_CASE("the check before arming: what the counting cannot see. A point that was moved within the half minute is not noticed")
{
    // This is what the decision gives up, and it is written here so that nobody takes it for a check of the points
    ArmCheckWorld world(MissionVehicle(kArduPilot, 6, 5, 3));
    world.load();
    REQUIRE(world.allRight());
    world.vehicle.has[Part::Fence][0].x += 1000;
    (void) world.check();
    CHECK(world.vehicle.reads.empty());
    CHECK(world.missions.plan(1)[Part::Fence][0].x != world.vehicle.has[Part::Fence][0].x);
    world.run(31s);
    (void) world.check();                               // after it, it is
    CHECK(world.readsOf(Part::Fence) == 5);
    CHECK(world.missions.plan(1)[Part::Fence][0].x == world.vehicle.has[Part::Fence][0].x);
}

TEST_CASE("the check before arming: a PX4 is not counted this way, it says its ids")
{
    ArmCheckWorld world(MissionVehicle(kPx4, 6, 5, 3));
    world.load();
    REQUIRE(world.allRight());
    (void) world.check();                               // no MISSION_CURRENT yet: it is read, as before
    CHECK(world.readsOf(Part::Mission) == 6);
}
