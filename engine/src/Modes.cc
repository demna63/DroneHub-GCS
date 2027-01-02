#include "Modes.h"

#include "Messages.h"

#include <algorithm>
#include <cctype>

namespace dh {

namespace {

/// px4_custom_mode.h of PX4: the main mode is in the third byte, the sub mode in the fourth
constexpr uint32_t px4(uint32_t main, uint32_t sub = 0) { return main << 16 | sub << 24; }
constexpr uint32_t kPosition = 3, kAuto = 4;

/// ArduCopter/mode.h
const std::vector<Mode> kCopter{
    {"stabilize", "Stabilize", 0},
    {"acro", "Acro", 1},
    {"alt_hold", "Altitude Hold", 2},
    {"auto", "Auto", 3},
    {"guided", "Guided", 4},
    {"loiter", "Loiter", 5},
    {"rtl", "RTL", 6},
    {"circle", "Circle", 7},
    {"land", "Land", 9},
    {"drift", "Drift", 11},
    {"sport", "Sport", 13},
    {"flip", "Flip", 14},
    {"autotune", "Autotune", 15},
    {"pos_hold", "Position Hold", 16},
    {"brake", "Brake", 17},
    {"throw", "Throw", 18},
    {"avoid_adsb", "Avoid ADSB", 19, false},
    {"guided_no_gps", "Guided No GPS", 20},
    {"smart_rtl", "Smart RTL", 21},
    {"flow_hold", "Flow Hold", 22},
    {"follow", "Follow", 23},
    {"zigzag", "ZigZag", 24},
    {"system_id", "SystemID", 25},
    {"autorotate", "Autorotate", 26, false},
    {"auto_rtl", "Auto RTL", 27, false},        // Auto calls itself so while it lands
    {"turtle", "Turtle", 28, false},            // raising the throttle arms, without checks and with the failsafes off (mode_turtle.cpp)
};

const std::vector<Mode> kPx4{
    {"manual", "Manual", px4(1)},
    {"altitude", "Altitude", px4(2)},
    {"position", "Position", px4(kPosition)},
    {"acro", "Acro", px4(5)},
    {"offboard", "Offboard", px4(6)},
    {"stabilized", "Stabilized", px4(7)},
    {"termination", "Termination", px4(10), false},
    {"altitude_cruise", "Altitude Cruise", px4(11)},
    {"orbit", "Orbit", px4(kPosition, 1), false},       // MAV_CMD_DO_ORBIT
    {"position_slow", "Position Slow", px4(kPosition, 2)},
    {"ready", "Ready", px4(kAuto, 1), false},
    {"takeoff", "Takeoff", px4(kAuto, 2), false},
    {"hold", "Hold", px4(kAuto, 3)},
    {"mission", "Mission", px4(kAuto, 4)},
    {"rtl", "Return", px4(kAuto, 5)},
    {"land", "Land", px4(kAuto, 6)},
    {"follow", "Follow Target", px4(kAuto, 8)},
    {"precision_land", "Precision Landing", px4(kAuto, 9)},
    {"vtol_takeoff", "VTOL Takeoff", px4(kAuto, 10), false},
    {"external1", "External 1", px4(kAuto, 11), false},     // of another program on the vehicle
    {"external2", "External 2", px4(kAuto, 12), false},
    {"external3", "External 3", px4(kAuto, 13), false},
    {"external4", "External 4", px4(kAuto, 14), false},
    {"external5", "External 5", px4(kAuto, 15), false},
    {"external6", "External 6", px4(kAuto, 16), false},
    {"external7", "External 7", px4(kAuto, 17), false},
    {"external8", "External 8", px4(kAuto, 18), false},
    {"guided_course", "Guided Course", px4(kAuto, 19), false},
};

template<typename Matches>
std::optional<Mode> find(const std::vector<Mode> &modes, const Matches &matches)
{
    const auto found = std::find_if(modes.begin(), modes.end(), matches);
    return found == modes.end() ? std::nullopt : std::optional(*found);
}

} // namespace

bool isMulticopter(uint8_t type)
{
    switch (type) {
    case MAV_TYPE_QUADROTOR:
    case MAV_TYPE_COAXIAL:
    case MAV_TYPE_HEXAROTOR:
    case MAV_TYPE_OCTOROTOR:
    case MAV_TYPE_TRICOPTER:
    case MAV_TYPE_DODECAROTOR:
    case MAV_TYPE_DECAROTOR:
        return true;
    default:
        return false;
    }
}

std::optional<std::string> modesDisagree(uint8_t autopilot, uint8_t type, const std::vector<SaidMode> &said)
{
    const auto same = [](std::string_view ours, std::string_view theirs) {
        return std::equal(ours.begin(), ours.end(), theirs.begin(), theirs.end(), [](char one, char other) {
            return std::tolower(static_cast<unsigned char>(one)) == std::tolower(static_cast<unsigned char>(other));
        });
    };
    for (const SaidMode &one : said) {
        const auto ours = find(modesOf(autopilot, type), [&](const Mode &mode) { return mode.customMode == one.customMode; });
        if (ours && !same(ours->label, one.name)) {
            return "the vehicle calls its mode " + std::to_string(one.customMode) + " \"" + one.name + "\", and for this kind of vehicle it is \""
                    + std::string(ours->label) + "\"";
        }
    }
    return {};
}

const std::vector<Mode> &modesOf(uint8_t autopilot, uint8_t type)
{
    static const std::vector<Mode> none;
    // ArduCopter is also the firmware of helicopters, with the same numbers
    if (autopilot == MAV_AUTOPILOT_ARDUPILOTMEGA && (isMulticopter(type) || type == MAV_TYPE_HELICOPTER)) {
        return kCopter;
    }
    return autopilot == MAV_AUTOPILOT_PX4 && isMulticopter(type) ? kPx4 : none;
}

std::optional<Mode> modeOf(uint8_t autopilot, uint8_t type, uint8_t baseMode, uint32_t customMode)
{
    if (!(baseMode & MAV_MODE_FLAG_CUSTOM_MODE_ENABLED)) {
        return {};
    }
    return find(modesOf(autopilot, type), [&](const Mode &mode) { return mode.customMode == customMode; });
}

std::optional<Mode> modeNamed(uint8_t autopilot, uint8_t type, std::string_view name)
{
    return find(modesOf(autopilot, type), [&](const Mode &mode) { return mode.name == name; });
}

std::optional<ModeParams> modeParams(uint8_t autopilot, uint8_t type, const Mode &mode)
{
    const auto known = find(modesOf(autopilot, type), [&](const Mode &one) { return one == mode; });
    if (!known || !known->canBeSet) {
        return {};
    }
    const float base = MAV_MODE_FLAG_CUSTOM_MODE_ENABLED;
    if (autopilot == MAV_AUTOPILOT_PX4) {
        return ModeParams{base, float(known->customMode >> 16 & 0xff), float(known->customMode >> 24)};
    }
    return ModeParams{base, float(known->customMode), 0};
}

} // namespace dh
