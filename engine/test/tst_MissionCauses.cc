#include <doctest.h>

#include <sstream>

#include "FakeMission.h"

using namespace fake;
using dh::MissionPlan;
using State = dh::Missions::State;
using Cause = dh::Missions::Cause;
using Reason = Cause::Reason;
using Uploaded = dh::Missions::Uploaded;

namespace {

constexpr uint8_t kArduPilot = MAV_AUTOPILOT_ARDUPILOTMEGA, kPx4 = MAV_AUTOPILOT_PX4;
constexpr uint8_t kBoth[] = {kArduPilot, kPx4};
const std::vector<Part> kMission{Part::Mission};

MissionVehicle with(uint8_t autopilot) { return MissionVehicle(autopilot, 8, 4, 3); }
MissionPlan another(int mission = 12) { return {waypoints(mission, 50), polygon(6), rallyPoints(2)}; }
bool isItem(const mavlink_message_t &message, Part part, int seq)
{
    return message.msgid == MAVLINK_MSG_ID_MISSION_ITEM_INT && Part(mavlink_msg_mission_item_int_get_mission_type(&message)) == part
        && mavlink_msg_mission_item_int_get_seq(&message) == seq;
}
std::string text(const Cause &cause)
{
    return std::to_string(int(cause.reason)) + "/" + (cause.item ? std::to_string(*cause.item) : "-") + "/" + (cause.result ? std::to_string(*cause.result) : "-");
}
bool is(const Cause &cause, Reason reason, std::optional<int> item = {}, std::optional<int> result = {})
{
    INFO(text(cause));
    const bool so = cause.reason == reason && cause.item == item && std::optional<int>(cause.result) == result;
    CHECK(so);
    return so;
}
/// Everything that onChange() is about
std::string shown(const MissionWorld &world)
{
    std::ostringstream all;
    const auto items = [&all](const dh::MissionItems &some) {
        for (const dh::MissionItem &one : some) {
            all << one.command << ',' << int(one.frame) << ',' << one.params[0] << ',' << one.x << ',' << one.y << ',' << one.z << ' ';
        }
    };
    for (const Part part : kParts) {
        const auto status = world.status(part);
        all << int(status.state) << status.why << text(status.cause) << status.count << ' ' << status.id.value_or(0) << ' ' << status.progress << '\n';
        items(world.missions.plan(1)[part]);
    }
    if (const auto home = world.missions.home(1)) {
        items({*home});
    }
    for (const auto &warning : world.missions.warnings(1)) {
        all << int(warning.kind) << warning.text;
    }
    if (const auto current = world.missions.current(1)) {
        all << '\n' << current->item << '/' << current->total.value_or(-1);
    }
    return all.str();
}

} // namespace

TEST_CASE("causes: why a part could not be read")
{
    uint8_t autopilot = kPx4;
    SUBCASE("ArduPilot") { autopilot = kArduPilot; }
    SUBCASE("PX4") {}
    {
        const bool px4 = autopilot == kPx4;
        MissionWorld world(with(autopilot));
        const auto cause = [&world]() {
            const auto all = world.load(kMission);
            REQUIRE(all.size() == 1);
            CHECK(all[0].status.state == State::Incomplete);
            CHECK(text(all[0].status.cause) == text(world.status().cause));
            return world.status().cause;
        };
        SUBCASE("no answer")
        {
            world.vehicle.answers = false;
            is(cause(), Reason::NoAnswer);
        }
        SUBCASE("no answer to one item")
        {
            world.toApp = [](const auto &message) { return isItem(message, Part::Mission, 3) ? 0 : 1; };
            is(cause(), Reason::NoAnswer, px4 ? 4 : 3);
        }
        SUBCASE("no answer to the home position")
        {
            if (!px4) {
                world.toApp = [](const auto &message) { return isItem(message, Part::Mission, 0) ? 0 : 1; };
                is(cause(), Reason::NoAnswer, 0);
            }
        }
        SUBCASE("refused for ever")
        {
            world.vehicle.busy = 1000000;
            if (px4) {                              // only a text
                is(cause(), Reason::NoAnswer);
            } else {
                is(cause(), Reason::Refused, {}, MAV_MISSION_DENIED);
            }
        }
        SUBCASE("only the old form")
        {
            world.vehicle.oldForm = true;
            is(cause(), Reason::OnlyRounded, px4 ? 1 : 0);
        }
        SUBCASE("the link does not take it")
        {
            world.wire->takes = false;
            is(cause(), Reason::LinkRefuses);
        }
        SUBCASE("broken off at the same item")
        {
            if (px4) {
                world.toApp = [&world](const auto &message) {
                    if (isItem(message, Part::Mission, 5)) {
                        world.wire->handler->received(Vehicle::bytes(world.vehicle.ack(Part::Mission, MAV_MISSION_ERROR)), 1);
                        return 0;
                    }
                    return 1;
                };
                is(cause(), Reason::BreaksOff, 6);
            }
        }
        SUBCASE("lost, and then complete without a cause")
        {
            world.load();
            REQUIRE(world.allRight());
            is(world.status().cause, Reason::None);
            world.off(20s);
            CHECK(world.status().state == State::Outdated);
            is(world.status().cause, Reason::Lost);
            world.run(60s);
            CHECK(world.right());
            is(world.status().cause, Reason::None);
        }
    }
    MissionWorld world(with(kPx4));
    std::vector<dh::Missions::Loaded> answer;
    world.missions.load(9, kMission, [&answer](const auto &all) { answer = all; });
    world.run(1s);
    REQUIRE(answer.size() == 1);
    is(answer[0].status.cause, Reason::NeverHeard);
}

TEST_CASE("causes: another vehicle with the same id, and two at the same time")
{
    MissionWorld world(with(kArduPilot));
    REQUIRE(world.upload(another()).size() == 3);           // it has said its number
    SUBCASE("another one")
    {
        world.off(20s);
        world.vehicle.uid = "other";
        world.vehicle.armed = true;                         // not read again
        world.run(5s);
        CHECK(world.status().state == State::Outdated);
        is(world.status().cause, Reason::AnotherVehicle);
    }
    SUBCASE("two")
    {
        world.secondSpeaks = true;
        for (int i = 0; i < 20 && !world.engine.vehicle(1)->twoAddresses; ++i) {
            world.step();
        }
        world.step();
        is(world.status().cause, Reason::TwoAddresses);
    }
    SUBCASE("it does not say its number any more")
    {
        world.off(20s);
        world.vehicle.uid.reset();
        world.run(30s);
        const auto all = world.upload(another(), kMission);
        REQUIRE(all.size() == 1);
        is(all[0].cause, Reason::NotIdentified);
    }
}

TEST_CASE("causes: why a part was not uploaded")
{
    uint8_t autopilot = kPx4;
    SUBCASE("ArduPilot") { autopilot = kArduPilot; }
    SUBCASE("PX4") {}
    {
        const bool px4 = autopilot == kPx4;
        Store store;
        MissionWorld world(with(autopilot), &store);
        world.load();
        const auto cause = [&world](const MissionPlan &plan) {
            const auto all = world.upload(plan, kMission);
            REQUIRE(all.size() == 1);
            CHECK_FALSE(all[0].uploaded());
            return all[0].cause;
        };
        SUBCASE("refused: the item, and what the vehicle has said")
        {
            world.vehicle.refuses[{Part::Mission, px4 ? 2 : 3}] = MAV_MISSION_UNSUPPORTED;
            is(cause(another()), Reason::Refused, 3, MAV_MISSION_UNSUPPORTED);
        }
        SUBCASE("no room")
        {
            world.vehicle.room[Part::Mission] = 5;
            is(cause(another()), Reason::Refused, {}, MAV_MISSION_NO_SPACE);
        }
        SUBCASE("cancelled by the vehicle")
        {
            world.vehicle.refuses[{Part::Mission, px4 ? 2 : 3}] = MAV_MISSION_OPERATION_CANCELLED;
            is(cause(another()), Reason::Cancelled, 3);
        }
        SUBCASE("busy")
        {
            world.vehicle.busy = 1000000;
            const Cause has = cause(another());
            is(has, Reason::Refused, {}, px4 ? MAV_MISSION_ERROR : MAV_MISSION_DENIED);
        }
        SUBCASE("no answer")
        {
            world.vehicle.answers = false;
            is(cause(another()), Reason::NoAnswer);
        }
        SUBCASE("an item never arrives")
        {
            world.toVehicle = [&](const auto &message) { return isItem(message, Part::Mission, px4 ? 4 : 5) ? 0 : 1; };
            const Cause has = cause(another());
            CAPTURE(text(has));
            CHECK((has.reason == Reason::StoppedAsking || has.reason == Reason::AsksAgain || has.reason == Reason::Cancelled));
            CHECK(has.item == 5);
        }
        SUBCASE("it accepts, and has another plan")
        {
            world.vehicle.keepsOld = true;
            is(cause(another(8)), Reason::AnotherPlan);
        }
        SUBCASE("armed")
        {
            world.vehicle.armed = true;
            world.run(2s);
            is(cause(another()), Reason::Armed);
        }
        SUBCASE("the heartbeat is old")
        {
            world.beats = false;
            world.run(4s);
            const Cause has = cause(another());
            CAPTURE(text(has));
            CHECK((has.reason == Reason::MayBeArmed || has.reason == Reason::Lost));
        }
        SUBCASE("something in the plan is wrong")
        {
            MissionPlan plan = another();
            plan.mission[4].params[0] = NAN;
            is(cause(plan), Reason::WrongPlan, 5);
            const auto all = world.upload(plan);
            REQUIRE(all.size() == 3);
            is(all[0].cause, Reason::WrongPlan, 5);
            is(all[1].cause, Reason::WrongPlan);
        }
        SUBCASE("it cannot be written down")
        {
            store.fails = "no space left on device";
            is(cause(another()), Reason::NotWrittenDown);
            store.wrong = "another program uses it";
            is(cause(another()), Reason::NotWrittenDown);
        }
        SUBCASE("one at a time")
        {
            world.missions.upload(1, another(), MissionWorld::home(), {});
            is(cause(another()), Reason::AnotherUpload);
        }
        SUBCASE("uploaded")
        {
            const auto all = world.upload(another());
            REQUIRE(all.size() == 3);
            for (const Uploaded &one : all) {
                CHECK(one.uploaded());
                is(one.cause, Reason::None);
            }
        }
    }
}

TEST_CASE("causes: what is wrong before arming, for each part")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(with(autopilot));
        world.load();
        auto checked = world.check();
        CHECK_FALSE(checked.ok);
        REQUIRE(checked.causes.size() == 3);
        CHECK(checked.causes[1].first == Part::Fence);
        is(checked.causes[1].second, Reason::Unverified);
        REQUIRE(world.upload(another()).size() == 3);
        checked = world.check();
        CHECK(checked.ok);
        CHECK(checked.causes.empty());
        const auto rally = std::exchange(world.vehicle.has[Part::Rally], {});
        const uint32_t id = std::exchange(world.vehicle.ids[Part::Rally], 0);
        checked = world.check();
        REQUIRE(checked.causes.size() == 1);
        CHECK(checked.causes[0].first == Part::Rally);
        is(checked.causes[0].second, Reason::Gone);
        world.vehicle.has[Part::Rally] = rally;
        world.vehicle.ids[Part::Rally] = id;
        CHECK(world.check().ok);
        if (autopilot == kArduPilot) {
            world.run(31s);             // a part that was read whole a moment ago would only be counted (#137)
            world.toApp = [](const auto &message) { return isItem(message, Part::Fence, 1) ? 0 : 1; };
            checked = world.check();
            CHECK_FALSE(checked.ok);
            REQUIRE(checked.causes.size() == 1);
            CHECK(checked.causes[0].first == Part::Fence);
            is(checked.causes[0].second, Reason::NoAnswer, 2);
        }
    }
    MissionWorld world(with(kArduPilot));
    world.load();
    world.vehicle.refuses[{Part::Mission, 3}] = MAV_MISSION_UNSUPPORTED;
    REQUIRE(world.upload(another(), kMission).size() == 1);
    const auto checked = world.check();
    REQUIRE(checked.causes.size() == 3);
    is(checked.causes[0].second, Reason::Untrusted);
}

TEST_CASE("changes: said in the tick in which something shows another thing, and in no other")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(with(autopilot));
        int calls = 0;
        world.missions.onChange([&calls](uint8_t systemId) {
            CHECK(systemId == 1);
            ++calls;
        });
        std::string before = shown(world);
        int changes = 0;
        const auto runs = [&](std::chrono::milliseconds time) {
            for (auto passed = 0ms; passed < time; passed += 100ms) {
                calls = 0;
                world.step();
                const std::string now = shown(world);
                CAPTURE(before);
                CAPTURE(now);
                CHECK(calls == int(now != before));
                changes += now != before;
                before = now;
            }
        };
        runs(3s);
        CHECK(changes == 0);
        world.missions.load(1);
        runs(20s);
        CHECK(changes > 10);
        CHECK(world.allRight());
        changes = 0;
        runs(20s);
        CHECK(changes == 0);                                // the heartbeats are no news
        world.missions.load(1, {Part::Rally}, {});          // the same plan again
        runs(10s);
        CHECK(changes > 0);
        world.vehicle.changesValues = true;
        MissionPlan plan = another();
        plan.mission[0].command = MAV_CMD_NAV_TAKEOFF;
        plan.mission[0].params[0] = 15;
        plan.mission[1].params[3] = 90;
        world.vehicle.saysCurrent = true;
        world.missions.upload(1, plan, MissionWorld::home(), {});
        runs(60s);
        CHECK(world.warns(dh::Missions::Warning::Kind::Changed, Part::Mission));
        world.vehicle.current = 3;
        changes = 0;
        runs(3s);
        CHECK(changes >= 1);
        world.vehicle.armed = true;                         // the warnings go
        changes = 0;
        runs(3s);
        CHECK(changes >= 1);
        world.beats = world.vehicle.answers = false;
        changes = 0;
        runs(20s);
        CHECK(changes >= 1);
        CHECK(world.status().state == State::Outdated);
        world.beats = world.vehicle.answers = true;
        world.vehicle.armed = false;
        world.vehicle.uid = "other";
        runs(60s);
        CHECK(world.allRight());
        world.each = 2000ms;                                // the link becomes very slow
        runs(120s);
    }
}

TEST_CASE("changes: after the answers. It may ask for the next thing, and end itself")
{
    MissionWorld world(with(kPx4));
    std::vector<std::string> order;
    world.missions.onChange([&](uint8_t) {
        if (world.status().state != State::Complete) {
            return;
        }
        order.push_back("changed");
        world.missions.onChange({});
        world.missions.load(1, {Part::Fence}, [&order](const auto &) { order.push_back("fence"); });
        world.missions.load(9, kMission, [&order](const auto &) { order.push_back("nobody"); });
    });
    world.missions.load(1, kMission, [&order](const auto &) { order.push_back("mission"); });
    world.run(20s);
    CHECK(order == std::vector<std::string>{"mission", "changed", "nobody", "fence"});
}
