#include <doctest.h>

#include "Messages.h"
#include "Modes.h"

#include <ostream>
#include <set>
#include <string>
#include <string_view>

using namespace dh;

namespace {
constexpr uint8_t kCopter = MAV_AUTOPILOT_ARDUPILOTMEGA, kPx4 = MAV_AUTOPILOT_PX4, kQuad = MAV_TYPE_QUADROTOR;
constexpr uint8_t kCustom = MAV_MODE_FLAG_CUSTOM_MODE_ENABLED;

std::string nameOf(uint8_t autopilot, uint32_t number, uint8_t baseMode = kCustom)
{
    const auto mode = modeOf(autopilot, kQuad, baseMode, number);
    return mode ? std::string(mode->name) : "-";
}
} // namespace

TEST_CASE("the mode of a heartbeat: the numbers of mode.h of ArduCopter and px4_custom_mode.h of PX4")
{
    CHECK(nameOf(kCopter, 0) == "stabilize");
    CHECK(nameOf(kCopter, 3) == "auto");
    CHECK(nameOf(kCopter, 4) == "guided");
    CHECK(nameOf(kCopter, 5) == "loiter");
    CHECK(nameOf(kCopter, 6) == "rtl");
    CHECK(nameOf(kCopter, 9) == "land");
    CHECK(nameOf(kCopter, 17) == "brake");
    CHECK(nameOf(kPx4, 0x00010000) == "manual");
    CHECK(nameOf(kPx4, 0x00030000) == "position");
    CHECK(nameOf(kPx4, 0x02030000) == "position_slow");
    CHECK(nameOf(kPx4, 0x02040000) == "takeoff");
    CHECK(nameOf(kPx4, 0x03040000) == "hold");
    CHECK(nameOf(kPx4, 0x04040000) == "mission");
    CHECK(nameOf(kPx4, 0x05040000) == "rtl");
    CHECK(nameOf(kPx4, 0x06040000) == "land");
}

TEST_CASE("a number that is not known has no name, and never the one of another mode")
{
    for (const uint32_t number : {8u, 10u, 12u, 29u, 99u, 0x05040000u}) {
        CAPTURE(number);
        CHECK(nameOf(kCopter, number) == "-");
    }
    // 6 is RTL of ArduCopter. 7 is a sub mode that PX4 had once. The two low bytes are reserved
    for (const uint32_t number : {0u, 6u, 0x00040000u, 0x07040000u, 0x14040000u, 0x00080000u, 0x05040001u}) {
        CAPTURE(number);
        CHECK(nameOf(kPx4, number) == "-");
    }
    CHECK(nameOf(kCopter, 6, 0) == "-");        // the number does not count without the flag
}

TEST_CASE("another autopilot or another type of vehicle: no modes, for the same number is something else there")
{
    for (const auto &[autopilot, type] : {std::pair<int, int>{kCopter, MAV_TYPE_FIXED_WING}, {kCopter, MAV_TYPE_GROUND_ROVER}, {kCopter, MAV_TYPE_SUBMARINE},
             {kCopter, MAV_TYPE_VTOL_FIXEDROTOR}, {kPx4, MAV_TYPE_FIXED_WING}, {kPx4, MAV_TYPE_VTOL_TILTROTOR}, {kPx4, MAV_TYPE_HELICOPTER},
             {kCopter, MAV_TYPE_GENERIC}, {MAV_AUTOPILOT_GENERIC, kQuad}, {MAV_AUTOPILOT_INVALID, kQuad}}) {
        CAPTURE(autopilot);
        CAPTURE(type);
        CHECK(modesOf(uint8_t(autopilot), uint8_t(type)).empty());
        CHECK_FALSE(modeOf(uint8_t(autopilot), uint8_t(type), kCustom, 6));
        CHECK_FALSE(modeNamed(uint8_t(autopilot), uint8_t(type), "rtl"));
    }
    for (const uint8_t type : {MAV_TYPE_QUADROTOR, MAV_TYPE_HEXAROTOR, MAV_TYPE_OCTOROTOR, MAV_TYPE_TRICOPTER, MAV_TYPE_COAXIAL,
             MAV_TYPE_DODECAROTOR, MAV_TYPE_DECAROTOR}) {
        CAPTURE(int(type));
        CHECK(modesOf(kCopter, type).size() == 26);
        CHECK(modesOf(kPx4, type).size() == 28);
    }
    CHECK(modesOf(kCopter, MAV_TYPE_HELICOPTER).size() == 26);
}

TEST_CASE("each name and each number is there once, and they lead to each other")
{
    for (const uint8_t autopilot : {kCopter, kPx4}) {
        CAPTURE(int(autopilot));
        std::set<std::string_view> names, labels;
        std::set<uint32_t> numbers;
        const auto &modes = modesOf(autopilot, kQuad);
        for (const Mode &mode : modes) {
            CAPTURE(mode.name);
            names.insert(mode.name);
            labels.insert(mode.label);
            numbers.insert(mode.customMode);
            CHECK_FALSE(mode.label.empty());
            const auto named = modeNamed(autopilot, kQuad, mode.name);
            REQUIRE(named);
            CHECK(named->customMode == mode.customMode);
            const auto numbered = modeOf(autopilot, kQuad, kCustom, mode.customMode);
            REQUIRE(numbered);
            CHECK(numbered->name == mode.name);
        }
        CHECK(names.size() == modes.size());
        CHECK(labels.size() == modes.size());
        CHECK(numbers.size() == modes.size());
        CHECK_FALSE(modeNamed(autopilot, kQuad, "RTL"));
        CHECK_FALSE(modeNamed(autopilot, kQuad, ""));
    }
}

TEST_CASE("MAV_CMD_DO_SET_MODE: the number is param2 for ArduCopter, and param2 and param3 for PX4. The heartbeat then has the same mode")
{
    const auto params = [](uint8_t autopilot, std::string_view name) {
        const auto mode = modeNamed(autopilot, kQuad, name);
        REQUIRE(mode);
        return modeParams(autopilot, kQuad, *mode);
    };
    auto is = params(kCopter, "rtl");
    REQUIRE(is);
    CHECK((is->base == 1 && is->main == 6 && is->sub == 0));
    is = params(kPx4, "rtl");
    REQUIRE(is);
    CHECK((is->base == 1 && is->main == 4 && is->sub == 5));
    is = params(kPx4, "land");
    REQUIRE(is);
    CHECK((is->base == 1 && is->main == 4 && is->sub == 6));
    is = params(kPx4, "position");
    REQUIRE(is);
    CHECK((is->base == 1 && is->main == 3 && is->sub == 0));
    for (const Mode &mode : modesOf(kPx4, kQuad)) {
        if (const auto one = modeParams(kPx4, kQuad, mode)) {
            CHECK((uint32_t(one->main) << 16 | uint32_t(one->sub) << 24) == mode.customMode);
        }
    }
}

TEST_CASE("a mode that must not be set has no params: after Takeoff of PX4 the next arming would be a takeoff")
{
    std::set<std::string_view> not_;
    for (const Mode &mode : modesOf(kPx4, kQuad)) {
        CHECK(modeParams(kPx4, kQuad, mode).has_value() == mode.canBeSet);
        if (!mode.canBeSet) {
            not_.insert(mode.name);
        }
    }
    CHECK(not_ == std::set<std::string_view>{"termination", "orbit", "ready", "takeoff", "vtol_takeoff", "external1", "external2", "external3", "external4",
              "external5", "external6", "external7", "external8", "guided_course"});
    for (const auto name : {"auto_rtl", "autorotate", "avoid_adsb"}) {
        CAPTURE(name);
        CHECK_FALSE(modeParams(kCopter, kQuad, *modeNamed(kCopter, kQuad, name)));
    }
    for (const uint8_t autopilot : {kCopter, kPx4}) {           // what an operator needs when something is wrong
        CHECK(modeParams(autopilot, kQuad, *modeNamed(autopilot, kQuad, "rtl")));
        CHECK(modeParams(autopilot, kQuad, *modeNamed(autopilot, kQuad, "land")));
    }
    // Of the other autopilot, made by hand, or of a plane
    CHECK_FALSE(modeParams(kPx4, kQuad, *modeNamed(kCopter, kQuad, "rtl")));
    CHECK_FALSE(modeParams(kPx4, kQuad, Mode{"takeoff", "Takeoff", 0x02040000, true}));
    CHECK_FALSE(modeParams(kCopter, MAV_TYPE_FIXED_WING, *modeNamed(kCopter, kQuad, "rtl")));
}
