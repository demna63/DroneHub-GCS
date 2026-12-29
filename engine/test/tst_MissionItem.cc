#include <doctest.h>

#include <cmath>
#include <limits>

#include "FakeMission.h"

using namespace fake;
using dh::MissionItem;
using dh::MissionItems;
using dh::MissionPlan;

namespace {

constexpr uint8_t kArduPilot = MAV_AUTOPILOT_ARDUPILOTMEGA, kPx4 = MAV_AUTOPILOT_PX4;
constexpr float kNan = std::numeric_limits<float>::quiet_NaN();

MissionItem command(uint16_t which, std::array<float, 4> params = {})
{
    return {which, MAV_FRAME_MISSION, 1, params, 0, 0, 0};
}
bool contains(const std::string &text, const std::string &part) { return text.find(part) != std::string::npos; }

} // namespace

TEST_CASE("mission: the home position and the target of DO_JUMP, there and back")
{
    const MissionItem home{MAV_CMD_NAV_WAYPOINT, MAV_FRAME_GLOBAL, 1, {}, 426000000, 446000000, 500};
    const MissionItems plan{waypoint(1), waypoint(2), command(MAV_CMD_DO_JUMP, {2, 5}), waypoint(3)};

    const MissionItems ardupilot = dh::missionToVehicle(kArduPilot, plan, home);
    REQUIRE(ardupilot.size() == 5);
    CHECK(same(ardupilot[0], home));
    CHECK(same(ardupilot[1], plan[0]));
    CHECK(ardupilot[3].params == std::array<float, 4>{2, 5, 0, 0});
    CHECK(same(dh::missionFromVehicle(kArduPilot, ardupilot), plan));

    const MissionItems px4 = dh::missionToVehicle(kPx4, plan, home);
    REQUIRE(px4.size() == 4);
    CHECK(same(px4[0], plan[0]));
    CHECK(px4[2].params == std::array<float, 4>{1, 5, 0, 0});
    CHECK(same(dh::missionFromVehicle(kPx4, px4), plan));

    CHECK(dh::missionFromVehicle(kArduPilot, {}).empty());          // after it was cleared it has no home position either
    CHECK(dh::missionFromVehicle(kArduPilot, {home}).empty());
    CHECK(dh::missionFromVehicle(kPx4, {home}).size() == 1);

    CHECK(dh::missionItemNumber(kArduPilot, Part::Mission, 3) == 3);
    CHECK(dh::missionItemNumber(kPx4, Part::Mission, 2) == 3);
    CHECK(dh::missionItemNumber(kArduPilot, Part::Fence, 2) == 3);
    CHECK(dh::missionItemNumber(kPx4, Part::Rally, 2) == 3);
}

TEST_CASE("mission: a command without a position is sent with frame 2, also when it was read with 0")
{
    MissionItems plan{waypoint(1), command(MAV_CMD_DO_JUMP, {1, 5}), waypoint(2)};
    plan[1].frame = plan[2].frame = MAV_FRAME_GLOBAL;
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        const MissionItems sent = dh::missionToVehicle(autopilot, plan, waypoint(0));
        const size_t first = autopilot == kArduPilot ? 1 : 0;
        CHECK(int(sent[first + 1].frame) == MAV_FRAME_MISSION);
        CHECK(int(sent[first + 2].frame) == MAV_FRAME_GLOBAL);
    }
}

TEST_CASE("mission: the opaque_id of PX4, of plans that were uploaded to PX4 1.18.0 and the numbers that it said")
{
    // tools/sitl/b9_measure/results: px4-measure.txt (autocontinue 1) and px4-before-reading.txt (autocontinue 0)
    MissionItems mission{{MAV_CMD_NAV_WAYPOINT, MAV_FRAME_GLOBAL_INT, 1, {}, 426600000, 446400000, 1750}};
    for (int i = 1; i < 6; ++i) {
        mission.push_back(waypoint(i));
    }
    CHECK(dh::missionId(mission) == 3308462456u);
    MissionItems fence;
    for (const auto &[x, y] : std::initializer_list<std::pair<int32_t, int32_t>>{
             {426699999, 446400000}, {426630901, 446495105}, {426519098, 446458778}, {426519098, 446341221}, {426630901, 446304894}}) {
        fence.push_back({MAV_CMD_NAV_FENCE_POLYGON_VERTEX_INCLUSION, MAV_FRAME_GLOBAL_INT, 1, {5}, x, y, 0});
    }
    CHECK(dh::missionId(fence) == 3951568305u);
    MissionItems rally;
    for (int i = 0; i < 3; ++i) {
        rally.push_back({MAV_CMD_NAV_RALLY_POINT, MAV_FRAME_GLOBAL_RELATIVE_ALT_INT, 1, {}, 426600000 + 5000 * i, 446400000 + 5000 * i, 40});
    }
    CHECK(dh::missionId(rally) == 3240241729u);

    mission.resize(4);
    for (MissionItem &item : mission) {
        item.autocontinue = 0;
    }
    CHECK(dh::missionId(mission) == 3720084231u);
    CHECK(dh::missionId({}) == 0);
}

TEST_CASE("mission: the scale of a position: degrees, metres of a local frame, or none")
{
    for (const int frame : {MAV_FRAME_GLOBAL, MAV_FRAME_GLOBAL_RELATIVE_ALT, MAV_FRAME_GLOBAL_INT, MAV_FRAME_GLOBAL_RELATIVE_ALT_INT,
                            MAV_FRAME_GLOBAL_TERRAIN_ALT, MAV_FRAME_GLOBAL_TERRAIN_ALT_INT}) {
        CHECK(dh::missionPositionScale(uint8_t(frame)) == 1e7);
    }
    for (const int frame : {MAV_FRAME_LOCAL_NED, MAV_FRAME_LOCAL_ENU, MAV_FRAME_LOCAL_OFFSET_NED, MAV_FRAME_BODY_NED, MAV_FRAME_BODY_OFFSET_NED,
                            MAV_FRAME_BODY_FRD, MAV_FRAME_LOCAL_FRD, MAV_FRAME_LOCAL_FLU}) {
        CHECK(dh::missionPositionScale(uint8_t(frame)) == 1e4);
    }
    CHECK(dh::missionPositionScale(MAV_FRAME_MISSION) == 1);
}

TEST_CASE("mission: is it the plan that was sent?")
{
    const MissionItems sent{waypoint(1), command(MAV_CMD_DO_CHANGE_SPEED, {1, 7.5f, -1}), waypoint(3)};
    MissionItems has = sent;
    const auto compared = [&](uint8_t autopilot = kArduPilot) { return dh::compareMission(autopilot, Part::Mission, sent, has); };
    const auto isSame = [&]() { const auto result = compared(); return result.other.empty() && result.changed.empty(); };
    CHECK(isSame());

    SUBCASE("a frame with _INT is the same one, and without a position 0 and 2 are") {
        has[0].frame = MAV_FRAME_GLOBAL_RELATIVE_ALT;
        has[1].frame = MAV_FRAME_GLOBAL;
        CHECK(isSame());
        has[0].frame = MAV_FRAME_GLOBAL;
        CHECK(contains(compared().other, "#1"));
    }
    SUBCASE("the position: 2 units of 1e-7 degrees, the altitude: 2 cm") {
        has[0].x += 2;
        has[2].y -= 2;
        has[2].z += 0.015f;
        CHECK(isSame());
        SUBCASE("x") { has[0].x += 1; }
        SUBCASE("y") { has[2].y -= 1; }
        SUBCASE("z") { has[2].z += 0.01f; }
        CHECK(!compared().other.empty());
    }
    SUBCASE("NaN is not 0") {
        MissionItems nan = sent;
        nan[0].params[3] = kNan;
        has[0].params[3] = kNan;
        CHECK(dh::compareMission(kPx4, Part::Mission, nan, has).changed.empty());
        const auto result = dh::compareMission(kPx4, Part::Mission, nan, sent);
        CHECK(result.other.empty());
        REQUIRE(result.changed.size() == 1);
        CHECK(result.changed[0].field == "param4");
        CHECK(std::isnan(result.changed[0].sent));
        CHECK(result.changed[0].has == 0);
    }
    SUBCASE("a yaw that ArduPilot does not keep: changed, and not another plan") {
        MissionItems yaw = sent;
        yaw[2].params[3] = 90;
        const auto result = dh::compareMission(kArduPilot, Part::Mission, yaw, has);
        CHECK(result.other.empty());
        REQUIRE(result.changed.size() == 1);
        CHECK(result.changed[0].item == 3);
        CHECK(result.changed[0].field == "param4");
        CHECK(result.changed[0].sent == 90);
        CHECK(result.changed[0].has == 0);
    }
    SUBCASE("autocontinue in a fence or a rally point means nothing, and comes back as 0: the same") {
        MissionItems fence{waypoint(1)};
        fence[0].autocontinue = 1;
        MissionItems back = fence;
        back[0].autocontinue = 0;
        for (const dh::MissionPart part : {dh::MissionPart::Fence, dh::MissionPart::Rally}) {
            const auto one = dh::compareMission(kArduPilot, part, fence, back);
            CHECK(one.other == "");
            CHECK(one.changed.empty());
        }
    }
    SUBCASE("autocontinue 0 that comes back as 1: changed") {
        MissionItems stops = sent;
        stops[0].autocontinue = 0;
        const auto result = dh::compareMission(kArduPilot, Part::Mission, stops, has);
        CHECK(result.other.empty());
        REQUIRE(result.changed.size() == 1);
        CHECK(result.changed[0].field == "autocontinue");
        CHECK(result.changed[0].sent == 0);
        CHECK(result.changed[0].has == 1);
        CHECK(dh::missionId(stops) != dh::missionId(has));
    }
    SUBCASE("another command or another number of items is another plan") {
        has[1].command = MAV_CMD_DO_SET_SERVO;
        CHECK(contains(compared().other, "#2"));
        has = sent;
        has.pop_back();
        CHECK(!compared().other.empty());
    }
    SUBCASE("ArduPilot keeps whole metres of a rally point: changed") {
        MissionItems high = rallyPoints(2), low = high;
        high[1].z = 40.6f;
        const auto result = dh::compareMission(kArduPilot, Part::Rally, high, low);
        CHECK(result.other.empty());
        REQUIRE(result.changed.size() == 1);
        CHECK(result.changed[0].item == 2);
        CHECK(result.changed[0].field == "z");
        low[1].z = 39;
        CHECK(!dh::compareMission(kArduPilot, Part::Rally, high, low).other.empty());
        low[1].z = 40;
        CHECK(!dh::compareMission(kPx4, Part::Rally, high, low).other.empty());
    }
}

TEST_CASE("mission: a place that is not on the earth is not sent")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        for (const dh::MissionPart part : dh::kMissionParts) {
            CAPTURE(int(part));
            MissionPlan plan{{waypoint(1), waypoint(2)}, polygon(4), rallyPoints(2)};
            MissionItem &item = plan[part][1];
            for (const auto &[x, y] : std::vector<std::pair<int32_t, int32_t>>{{900000000, 1800000000}, {-900000000, -1800000000}, {0, 0}}) {
                item.x = x;
                item.y = y;
                CHECK(dh::missionProblem(autopilot, plan) == "");
            }
            for (const int32_t x : {900000001, -900000001, INT32_MAX, INT32_MIN}) {
                item.x = x;
                item.y = 446400000;
                const std::string text = dh::missionProblem(autopilot, plan);
                CAPTURE(text);
                CHECK(contains(text, dh::missionPartName(part)));
                CHECK(contains(text, "#2"));
                CHECK(contains(text, "latitude"));
            }
            for (const int32_t y : {1800000001, -1800000001, INT32_MAX, INT32_MIN}) {
                item.x = 426600000;
                item.y = y;
                const std::string text = dh::missionProblem(autopilot, plan);
                CAPTURE(text);
                CHECK(contains(text, "#2"));
                CHECK(contains(text, "longitude"));
            }
        }
        MissionPlan plan{{waypoint(1), command(MAV_CMD_DO_JUMP, {1, 2})}, {}, {}};
        plan.mission[1].x = INT32_MAX;                  // it has no place
        CHECK(dh::missionProblem(autopilot, plan) == "");
    }
}

TEST_CASE("mission: what is not sent")
{
    MissionPlan plan{{waypoint(1), command(MAV_CMD_DO_JUMP, {1, 2}), waypoint(2)}, polygon(4), rallyPoints(2)};
    const auto problem = [&](uint8_t autopilot = kArduPilot) { return dh::missionProblem(autopilot, plan); };
    const auto refused = [&](const std::string &part, const std::string &item) {
        for (const uint8_t autopilot : {kArduPilot, kPx4}) {
            const std::string text = problem(autopilot);
            CAPTURE(text);
            CHECK(contains(text, part));
            CHECK(contains(text, item));
        }
    };
    REQUIRE(problem() == "");
    REQUIRE(problem(kPx4) == "");
    REQUIRE(dh::missionProblem(kPx4, {}) == "");

    SUBCASE("a waypoint in the fence") { plan.fence.push_back(waypoint(1)); refused("fence", "#5"); }
    SUBCASE("a waypoint in the rally points") { plan.rally[1] = waypoint(1); refused("rally", "#2"); }
    SUBCASE("a rally point in the mission") { plan.mission.push_back(rallyPoints(1)[0]); refused("mission", "#4"); }
    SUBCASE("a corner of a fence in the mission") { plan.mission[0] = polygon(3)[0]; refused("mission", "#1"); }
    SUBCASE("a polygon of two points") { plan.fence = polygon(2); refused("fence", "#1"); }
    SUBCASE("a polygon that has fewer points than it says") { plan.fence.pop_back(); refused("fence", "#1"); }
    SUBCASE("a polygon whose points say different numbers") { plan.fence[2].params[0] = 3; refused("fence", "#3"); }
    SUBCASE("two polygons and a circle are right") {
        const MissionItems more = polygon(3);
        plan.fence.insert(plan.fence.end(), more.begin(), more.end());
        plan.fence.push_back({MAV_CMD_NAV_FENCE_CIRCLE_EXCLUSION, MAV_FRAME_GLOBAL, 1, {50}, 426600000, 446400000, 0});
        CHECK(problem() == "");
    }
    SUBCASE("NaN or infinite") {
        SUBCASE("param1") { plan.mission[0].params[0] = kNan; }
        SUBCASE("altitude") { plan.mission[0].z = kNan; }
        SUBCASE("infinite yaw") { plan.mission[0].params[3] = INFINITY; }
        refused("mission", "#1");
    }
    SUBCASE("NaN as the yaw of a waypoint means: not given") {
        plan.mission[0].params[3] = kNan;
        CHECK(problem() == "");
        CHECK(problem(kPx4) == "");
    }
    SUBCASE("DO_JUMP out of the plan") {
        SUBCASE("after the end") { plan.mission[1].params[0] = 4; }
        SUBCASE("to the home position") { plan.mission[1].params[0] = 0; }
        SUBCASE("between two") { plan.mission[1].params[0] = 1.5f; }
        refused("mission", "#2");
    }
    SUBCASE("a waypoint without a frame, or with a local one") {
        SUBCASE("mission") { plan.mission[0].frame = MAV_FRAME_MISSION; }
        SUBCASE("local") { plan.mission[0].frame = MAV_FRAME_LOCAL_NED; }
        refused("mission", "#1");
    }
    SUBCASE("a command without a position: frame 0 is how ArduPilot gives it back. No other one") {
        plan.mission[1].frame = MAV_FRAME_GLOBAL;
        CHECK(problem() == "");
        CHECK(problem(kPx4) == "");
        plan.mission[1].frame = MAV_FRAME_GLOBAL_RELATIVE_ALT;
        refused("mission", "#2");
    }
    SUBCASE("above the terrain: ArduPilot only, and not in a fence") {
        plan.mission[0].frame = MAV_FRAME_GLOBAL_TERRAIN_ALT;
        CHECK(problem() == "");
        CHECK(contains(problem(kPx4), "#1"));
        plan.mission[0].frame = MAV_FRAME_GLOBAL_TERRAIN_ALT_INT;
        CHECK(problem() == "");
        CHECK(contains(problem(kPx4), "#1"));
        plan.mission[0].frame = MAV_FRAME_GLOBAL;
        plan.fence[0].frame = MAV_FRAME_GLOBAL_TERRAIN_ALT;
        refused("fence", "#1");
    }
}
