#include <doctest.h>

#include "Messages.h"
#include "Modes.h"

#include <ostream>
#include <set>
#include <string>
#include <string_view>
#include <vector>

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

TEST_CASE("the mode of a heartbeat: every number of mode.h of ArduCopter and px4_custom_mode.h of PX4")
{
    struct Known { uint32_t number; std::string name, label; };
    const auto check = [](uint8_t autopilot, const std::vector<Known> &all) {
        CAPTURE(int(autopilot));
        CHECK(modesOf(autopilot, kQuad).size() == all.size());
        for (const Known &one : all) {
            CAPTURE(one.number);
            const auto mode = modeOf(autopilot, kQuad, kCustom, one.number);
            REQUIRE(mode);
            CHECK(std::string(mode->name) == one.name);
            CHECK(std::string(mode->label) == one.label);
        }
    };
    check(kCopter, {
        {0, "stabilize", "Stabilize"},
        {1, "acro", "Acro"},
        {2, "alt_hold", "Altitude Hold"},
        {3, "auto", "Auto"},
        {4, "guided", "Guided"},
        {5, "loiter", "Loiter"},
        {6, "rtl", "RTL"},
        {7, "circle", "Circle"},
        {9, "land", "Land"},
        {11, "drift", "Drift"},
        {13, "sport", "Sport"},
        {14, "flip", "Flip"},
        {15, "autotune", "Autotune"},
        {16, "pos_hold", "Position Hold"},
        {17, "brake", "Brake"},
        {18, "throw", "Throw"},
        {19, "avoid_adsb", "Avoid ADSB"},
        {20, "guided_no_gps", "Guided No GPS"},
        {21, "smart_rtl", "Smart RTL"},
        {22, "flow_hold", "Flow Hold"},
        {23, "follow", "Follow"},
        {24, "zigzag", "ZigZag"},
        {25, "system_id", "SystemID"},
        {26, "autorotate", "Autorotate"},
        {27, "auto_rtl", "Auto RTL"},
        {28, "turtle", "Turtle"},
    });
    check(kPx4, {
        {0x00010000, "manual", "Manual"},
        {0x00020000, "altitude", "Altitude"},
        {0x00030000, "position", "Position"},
        {0x00050000, "acro", "Acro"},
        {0x00060000, "offboard", "Offboard"},
        {0x00070000, "stabilized", "Stabilized"},
        {0x000a0000, "termination", "Termination"},
        {0x000b0000, "altitude_cruise", "Altitude Cruise"},
        {0x01030000, "orbit", "Orbit"},
        {0x02030000, "position_slow", "Position Slow"},
        {0x01040000, "ready", "Ready"},
        {0x02040000, "takeoff", "Takeoff"},
        {0x03040000, "hold", "Hold"},
        {0x04040000, "mission", "Mission"},
        {0x05040000, "rtl", "Return"},
        {0x06040000, "land", "Land"},
        {0x08040000, "follow", "Follow Target"},
        {0x09040000, "precision_land", "Precision Landing"},
        {0x0a040000, "vtol_takeoff", "VTOL Takeoff"},
        {0x0b040000, "external1", "External 1"},
        {0x0c040000, "external2", "External 2"},
        {0x0d040000, "external3", "External 3"},
        {0x0e040000, "external4", "External 4"},
        {0x0f040000, "external5", "External 5"},
        {0x10040000, "external6", "External 6"},
        {0x11040000, "external7", "External 7"},
        {0x12040000, "external8", "External 8"},
        {0x13040000, "guided_course", "Guided Course"},
    });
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

TEST_CASE("a mode that must not be set has no params: after Takeoff of PX4 the next arming would be a takeoff, and in Turtle "
          "of ArduCopter the throttle arms")
{
    const auto forbidden = [](uint8_t autopilot) {
        std::set<std::string> names;
        for (const Mode &mode : modesOf(autopilot, kQuad)) {
            CHECK(modeParams(autopilot, kQuad, mode).has_value() == mode.canBeSet);
            if (!mode.canBeSet) {
                names.insert(std::string(mode.name));
            }
        }
        return names;
    };
    CHECK(forbidden(kCopter) == std::set<std::string>{"auto_rtl", "autorotate", "avoid_adsb", "turtle"});
    CHECK(forbidden(kPx4) == std::set<std::string>{"termination", "orbit", "ready", "takeoff", "vtol_takeoff", "external1", "external2", "external3",
              "external4", "external5", "external6", "external7", "external8", "guided_course"});
    for (const uint8_t autopilot : {kCopter, kPx4}) {           // what an operator needs when something is wrong
        CHECK(modeParams(autopilot, kQuad, *modeNamed(autopilot, kQuad, "rtl")));
        CHECK(modeParams(autopilot, kQuad, *modeNamed(autopilot, kQuad, "land")));
    }
    const auto turtle = modeOf(kCopter, kQuad, kCustom, 28);         // set with the transmitter: it is shown as what it is
    REQUIRE(turtle);
    CHECK(turtle->name == "turtle");
    CHECK(turtle->label == "Turtle");
    CHECK_FALSE(modeParams(kCopter, kQuad, *turtle));
    // Of the other autopilot, made by hand, or of a plane
    CHECK_FALSE(modeParams(kPx4, kQuad, *modeNamed(kCopter, kQuad, "rtl")));
    CHECK_FALSE(modeParams(kPx4, kQuad, Mode{"takeoff", "Takeoff", 0x02040000, true}));
    CHECK_FALSE(modeParams(kCopter, MAV_TYPE_FIXED_WING, *modeNamed(kCopter, kQuad, "rtl")));
}

TEST_CASE("what the vehicle says of its modes: ArduCopter 4.7.3 agrees with the table, a QuadPlane that calls itself a quadrotor does not")
{
    // ArduCopter/mode.h, name() of every mode, with its number
    const std::vector<SaidMode> copter{
        {27, "Auto RTL"}, {3, "Auto"}, {1, "Acro"}, {0, "Stabilize"}, {2, "Altitude Hold"}, {7, "Circle"}, {5, "Loiter"}, {4, "Guided"},
        {9, "Land"}, {6, "RTL"}, {11, "Drift"}, {13, "Sport"}, {14, "Flip"}, {15, "Autotune"}, {16, "Position Hold"}, {17, "Brake"},
        {18, "Throw"}, {19, "Avoid ADSB"}, {20, "Guided No GPS"}, {21, "Smart RTL"}, {22, "Flow Hold"}, {23, "Follow"}, {24, "ZigZag"},
        {25, "SystemID"}, {26, "Autorotate"}, {28, "Turtle"},
    };
    CHECK(modesOf(kCopter, kQuad).size() == copter.size());
    CHECK_FALSE(modesDisagree(kCopter, kQuad, copter));
    CHECK_FALSE(modesDisagree(kCopter, MAV_TYPE_HELICOPTER, copter));

    // ArduPlane/mode.h: with Q_MAV_TYPE 2 its HEARTBEAT says MAV_TYPE_QUADROTOR
    const std::vector<SaidMode> plane{
        {0, "Manual"}, {1, "Circle"}, {2, "Stabilize"}, {3, "Training"}, {4, "Acro"}, {5, "FBWA"}, {6, "FBWB"}, {7, "Cruise"}, {8, "Autotune"},
        {10, "Auto"}, {11, "RTL"}, {12, "Loiter"}, {13, "Takeoff"}, {14, "Avoid ADSB"}, {15, "Guided"}, {17, "QStabilize"}, {18, "QHover"},
        {19, "QLoiter"}, {20, "QLand"}, {21, "QRTL"}, {22, "QAutotune"}, {23, "QAcro"}, {24, "Thermal"}, {25, "Loiter to QLand"}, {26, "Autoland"},
    };
    const auto why = modesDisagree(kCopter, kQuad, plane);
    REQUIRE(why);
    CHECK(*why == "the vehicle calls its mode 0 \"Manual\", and for this kind of vehicle it is \"Stabilize\"");
    // Every number that both know is another mode: one alone is enough to see it
    for (const SaidMode &one : plane) {
        CAPTURE(one.customMode);
        CHECK(modesDisagree(kCopter, kQuad, {one}).has_value() == modeOf(kCopter, kQuad, kCustom, one.customMode).has_value());
    }
    const auto rtl = modesDisagree(kCopter, kQuad, {{6, "FBWB"}});
    REQUIRE(rtl);
    CHECK(*rtl == "the vehicle calls its mode 6 \"FBWB\", and for this kind of vehicle it is \"RTL\"");
}

TEST_CASE("what the vehicle says of its modes: the case of the letters is nothing, a mode only one of the two knows is no disagreement")
{
    CHECK_FALSE(modesDisagree(kCopter, kQuad, {}));
    CHECK_FALSE(modesDisagree(kCopter, kQuad, {{6, "rtl"}, {16, "POSITION HOLD"}}));
    CHECK_FALSE(modesDisagree(kCopter, kQuad, {{6, "RTL"}, {45, "Guided custom of a script"}}));    // mode_guided_custom
    CHECK(modesDisagree(kCopter, kQuad, {{6, "RTL "}}));
    CHECK(modesDisagree(kCopter, kQuad, {{6, "RT"}}));
    CHECK(modesDisagree(kCopter, kQuad, {{6, ""}}));
    // A vehicle of which there is no table: nothing to disagree with
    CHECK_FALSE(modesDisagree(kCopter, MAV_TYPE_FIXED_WING, {{6, "FBWB"}}));
}

TEST_CASE("what the vehicle says of its modes: a CUAV v5 with ArduCopter 4.7.3, as it answered on 2027-01-01")
{
    // Asked one by one (MAV_CMD_REQUEST_MESSAGE 435, param2 = index 1..24): 24 answers. Asked for all of them (param2 = 0),
    // this firmware sent the first alone. Sport (13) and Autorotate (26) are not in this build
    const std::vector<SaidMode> said{
        {27, "Auto RTL"}, {3, "Auto"}, {1, "Acro"}, {0, "Stabilize"}, {2, "Altitude Hold"}, {7, "Circle"}, {5, "Loiter"}, {4, "Guided"},
        {9, "Land"}, {6, "RTL"}, {11, "Drift"}, {14, "Flip"}, {15, "Autotune"}, {16, "Position Hold"}, {17, "Brake"}, {18, "Throw"},
        {19, "Avoid ADSB"}, {20, "Guided No GPS"}, {21, "Smart RTL"}, {22, "Flow Hold"}, {23, "Follow"}, {24, "ZigZag"}, {25, "SystemID"},
        {28, "Turtle"},
    };
    CHECK_FALSE(modesDisagree(kCopter, kQuad, said));
    for (const SaidMode &one : said) {
        CAPTURE(one.customMode);
        CHECK(modeOf(kCopter, kQuad, kCustom, one.customMode).has_value());
    }
}
