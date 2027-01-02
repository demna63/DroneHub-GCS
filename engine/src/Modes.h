#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dh {

/// A flight mode of ArduCopter 4.7 or of a PX4 1.18 multicopter. The table is written by hand: neither says all of it over MAVLink
struct Mode
{
    std::string_view name;      ///< of ours, for commands: "rtl". One for each mode of an autopilot
    std::string_view label;     ///< as the autopilot calls it: "Return"
    uint32_t customMode = 0;    ///< of HEARTBEAT
    bool canBeSet = true;       ///< by MAV_CMD_DO_SET_MODE. Not: Takeoff of PX4, in which the next arming is a takeoff, Turtle of
                                ///< ArduCopter, in which the throttle arms, what only the vehicle itself goes into, and those of which
                                ///< nobody knows what they do

    bool operator==(const Mode &other) const { return customMode == other.customMode && name == other.name; }
};

/// param1 to param3 of MAV_CMD_DO_SET_MODE
struct ModeParams { float base = 0, main = 0, sub = 0; };

/// All that are known. Empty for another autopilot (MAV_AUTOPILOT) and for a plane, a VTOL or a rover (MAV_TYPE):
/// the same number is something else there
const std::vector<Mode> &modesOf(uint8_t autopilot, uint8_t type);
/// Of a HEARTBEAT. Empty: not known, or `baseMode` says that there is no such number
std::optional<Mode> modeOf(uint8_t autopilot, uint8_t type, uint8_t baseMode, uint32_t customMode);
/// By `name`, also one that cannot be set
std::optional<Mode> modeNamed(uint8_t autopilot, uint8_t type, std::string_view name);
/// Empty: this one cannot be set, or it is not one of this vehicle
std::optional<ModeParams> modeParams(uint8_t autopilot, uint8_t type, const Mode &mode);

/// Not a helicopter
bool isMulticopter(uint8_t type);

/// A mode as the vehicle itself names it, in AVAILABLE_MODES
struct SaidMode
{
    uint32_t customMode = 0;
    std::string name;
};

/// Whether what the vehicle says of its modes is what the table of this MAV_TYPE says. Empty: every number that both know
/// has the same name. Otherwise which one has not, for the user.
/// HEARTBEAT.type is not enough: a QuadPlane of ArduPlane calls itself what Q_MAV_TYPE says, also a quadrotor, and its
/// number 6 is FBWB, not RTL. A number that only one of the two knows is no disagreement: a firmware built without a mode,
/// or a mode of a script
std::optional<std::string> modesDisagree(uint8_t autopilot, uint8_t type, const std::vector<SaidMode> &said);

} // namespace dh
