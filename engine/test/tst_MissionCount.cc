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
// before every arming. Owner's decision (2027-01-01, #137): the plan is read when the question "Arm?" is shown
// (readBeforeArm), and only after that reading, once, the check counts. In every other case it reads, as it always did

namespace {

bool isSecondOfFence(const mavlink_message_t &message)
{
    return message.msgid == MAVLINK_MSG_ID_MISSION_ITEM_INT && mavlink_msg_mission_item_int_get_seq(&message) == 1
        && Part(mavlink_msg_mission_item_int_get_mission_type(&message)) == Part::Fence;
}

struct ArmCheckWorld : CountWorld
{
    using CountWorld::CountWorld;
    std::optional<dh::Missions::Checked> checked;
    void ask()
    {
        checked.reset();
        missions.checkBeforeArm(1, [this](const auto &result) { checked = result; });
    }
    /// How long it takes until there is an answer
    std::chrono::milliseconds answer()
    {
        const auto began = now;
        for (int i = 0; i < 3000 && !checked; ++i) {
            step();
        }
        REQUIRE(checked);
        return std::chrono::duration_cast<std::chrono::milliseconds>(now - began);
    }
    std::chrono::milliseconds check()
    {
        forget();
        ask();
        return answer();
    }
    void opens()
    {
        forget();
        missions.readBeforeArm(1);
    }
    bool idle() const
    {
        return std::all_of(std::begin(kParts), std::end(kParts), [this](Part part) { return status(part).state != State::Loading; });
    }
    void opensAndReads()
    {
        opens();
        for (int i = 0; i < 3000 && (i < 2 || !idle()); ++i) {
            step();
        }
        REQUIRE(allRight());
        run(500ms + each);
    }
    int readsOf(Part part) const { return int(std::count_if(vehicle.reads.begin(), vehicle.reads.end(), [part](const auto &one) { return one.first == part; })); }
    bool readAll() const { return readsOf(Part::Mission) == 7 && readsOf(Part::Fence) == 5 && readsOf(Part::Rally) == 3; }
};

} // namespace

TEST_CASE("before arming: the plan is read when the question is shown, and the check after it only counts")
{
    ArmCheckWorld world(MissionVehicle(kArduPilot, 6, 5, 3));
    world.load();
    (void) world.check();
    REQUIRE(world.readAll());
    const std::string whole = world.checked->why;       // what a whole reading says
    world.each = 300ms;
    world.opensAndReads();
    CHECK(world.readAll());

    const auto took = world.check();
    world.run(500ms);                                   // the last acknowledgement is still on its way
    CHECK(world.checked->why == whole);
    CHECK(world.vehicle.reads.empty());
    CHECK(world.vehicle.lists == std::vector<Part>{Part::Mission, Part::Fence, Part::Rally});
    CHECK(world.vehicle.acks.size() == 3);              // the vehicle is told each time that the reading has ended
    CHECK(took <= 2500ms);
    CHECK(world.allRight());
    CHECK(world.missions.plan(1)[Part::Fence].size() == 5);
}

TEST_CASE("before arming: it counts once. The next check reads, and so does one without the question, or half a minute after it")
{
    ArmCheckWorld world(MissionVehicle(kArduPilot, 6, 5, 3));
    world.load();
    (void) world.check();
    CHECK(world.readAll());                             // read a moment ago, but nobody was asked
    (void) world.check();
    CHECK(world.readAll());

    world.opensAndReads();
    (void) world.check();
    CHECK(world.vehicle.reads.empty());
    (void) world.check();
    CHECK(world.readAll());

    world.opensAndReads();
    world.run(31s);
    (void) world.check();
    CHECK(world.readAll());

    world.opensAndReads();
    world.load();                                       // any other reading ends it
    (void) world.check();
    CHECK(world.readAll());
}

TEST_CASE("before arming: a count does not make the plan newer. Armed elsewhere more than 30 s after the reading, that is said")
{
    for (const auto later : {1s, 10s}) {                // after the reading 28 s, then the count, and then this
        CAPTURE(later.count());
        ArmCheckWorld world(MissionVehicle(kArduPilot, 6, 5, 3));
        world.load();
        world.opensAndReads();
        world.run(25s);
        (void) world.check();
        REQUIRE(world.vehicle.reads.empty());
        world.run(later);
        world.vehicle.armed = true;
        world.run(1s);
        const auto warnings = world.missions.warnings(1);
        const auto said = std::count_if(warnings.begin(), warnings.end(), [](const auto &one) { return one.kind == dh::Missions::Warning::Kind::RecheckFailed; });
        CHECK(said == (later > 5s ? 3 : 0));
    }
}

TEST_CASE("before arming: another plan with as many items, sent before the question, is found")
{
    ArmCheckWorld world(MissionVehicle(kArduPilot, 6, 5, 3));
    world.load();
    REQUIRE(world.allRight());
    world.vehicle.has[Part::Mission].back().z = 80;
    world.opensAndReads();
    CHECK(world.missions.plan(1).mission.back().z == 80);
    (void) world.check();
    CHECK(world.missions.plan(1).mission.back().z == 80);
}

TEST_CASE("before arming: after the question, another number of items is read, and as many others are not noticed")
{
    ArmCheckWorld world(MissionVehicle(kArduPilot, 6, 5, 3));
    world.load();
    world.opensAndReads();
    world.vehicle.has[Part::Fence] = polygon(4);
    (void) world.check();
    CHECK(world.readsOf(Part::Mission) == 0);
    CHECK(world.readsOf(Part::Fence) == 4);
    CHECK(world.readsOf(Part::Rally) == 0);
    CHECK(world.missions.plan(1)[Part::Fence].size() == 4);

    // What the decision gives up: only between the question and the answer of the user
    world.opensAndReads();
    world.vehicle.has[Part::Mission].back().z = 80;
    (void) world.check();
    CHECK(world.vehicle.reads.empty());
    (void) world.check();
    CHECK(world.missions.plan(1).mission.back().z == 80);
}

TEST_CASE("before arming: who confirms while it is still being read waits for the rest, and nothing is read twice")
{
    ArmCheckWorld world(MissionVehicle(kArduPilot, 6, 5, 3));
    world.load();
    world.each = 300ms;
    world.opens();
    for (int i = 0; i < 300 && world.vehicle.reads.size() < 2; ++i) {
        world.step();
    }
    REQUIRE(world.vehicle.reads.size() >= 2);
    world.ask();
    (void) world.answer();
    CHECK(world.readAll());
    CHECK(world.vehicle.lists.size() == 4);             // only the part that was on its way is counted
}

TEST_CASE("before arming: a part that could not be read for the question is read by the check")
{
    ArmCheckWorld world(MissionVehicle(kArduPilot, 6, 5, 3));
    world.load();
    world.toApp = [](const auto &message) { return isSecondOfFence(message) ? 0 : 1; };
    world.opens();
    for (int i = 0; i < 3000 && (i < 2 || !world.idle()); ++i) {
        world.step();
    }
    REQUIRE(world.status(Part::Fence).state == State::Incomplete);
    world.toApp = [](const auto &) { return 1; };
    (void) world.check();
    CHECK(world.readsOf(Part::Fence) == 5);
    CHECK(world.readsOf(Part::Mission) == 0);
}

TEST_CASE("before arming: who asks for the geofence meanwhile gets it from this reading, and it is not read a second time")
{
    ArmCheckWorld world(MissionVehicle(kArduPilot, 6, 5, 3));
    world.load();
    world.opens();
    world.missions.readBeforeArm(1);                    // the question is shown again: one reading is enough
    std::vector<dh::Missions::Loaded> fence;
    int answers = 0;
    world.missions.load(1, {Part::Fence}, [&](const auto &all) { fence = all; ++answers; });
    for (int i = 0; i < 3000 && (i < 2 || !world.idle()); ++i) {
        world.step();
    }
    world.run(1s);
    REQUIRE(answers == 1);
    REQUIRE(fence.size() == 1);
    CHECK(fence[0].part == Part::Fence);
    CHECK(fence[0].status.state == State::Complete);
    CHECK(world.readAll());
    (void) world.check();
    CHECK(world.vehicle.reads.empty());
}

TEST_CASE("before arming: nothing is read for the question from a PX4, from an armed vehicle or from one that is not known")
{
    ArmCheckWorld px4(MissionVehicle(kPx4, 6, 5, 3));
    px4.load();
    px4.opens();
    px4.run(2s);
    CHECK(px4.vehicle.lists.empty());

    ArmCheckWorld armed(MissionVehicle(kArduPilot, 6, 5, 3));
    armed.load();
    armed.vehicle.armed = true;
    armed.run(2s);
    armed.opens();
    armed.run(2s);
    CHECK(armed.vehicle.lists.empty());
    armed.missions.readBeforeArm(9);
    armed.run(1s);
    CHECK(armed.vehicle.lists.empty());
}
