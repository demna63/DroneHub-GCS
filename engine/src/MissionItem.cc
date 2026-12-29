#include "MissionItem.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace dh {

namespace {

enum class Place { Has, HasNone, Unknown };

/// Whether a command of a mission is about a place. By MAVLink, and where ArduPilot sees it in another way: Unknown. That is
/// also what somebody will add one day: the vehicle decides
Place placeOf(uint16_t command)
{
    switch (command) {
    case MAV_CMD_NAV_WAYPOINT:
    case MAV_CMD_NAV_LOITER_UNLIM:
    case MAV_CMD_NAV_LOITER_TURNS:
    case MAV_CMD_NAV_LOITER_TIME:
    case MAV_CMD_NAV_LAND:
    case MAV_CMD_NAV_TAKEOFF:
    case MAV_CMD_NAV_LOITER_TO_ALT:
    case MAV_CMD_NAV_SPLINE_WAYPOINT:
    case MAV_CMD_NAV_VTOL_TAKEOFF:
    case MAV_CMD_NAV_VTOL_LAND:
    case MAV_CMD_NAV_PAYLOAD_PLACE:
    case MAV_CMD_DO_SET_ROI_LOCATION:
        return Place::Has;
    case MAV_CMD_NAV_RETURN_TO_LAUNCH:
    case MAV_CMD_NAV_DELAY:
    case MAV_CMD_CONDITION_DELAY:
    case MAV_CMD_CONDITION_DISTANCE:
    case MAV_CMD_CONDITION_YAW:
    case MAV_CMD_DO_SET_MODE:
    case MAV_CMD_DO_JUMP:
    case MAV_CMD_DO_CHANGE_SPEED:
    case MAV_CMD_DO_SET_RELAY:
    case MAV_CMD_DO_REPEAT_RELAY:
    case MAV_CMD_DO_SET_SERVO:
    case MAV_CMD_DO_REPEAT_SERVO:
    case MAV_CMD_DO_SET_ROI_NONE:
    case MAV_CMD_DO_DIGICAM_CONFIGURE:
    case MAV_CMD_DO_DIGICAM_CONTROL:
    case MAV_CMD_DO_SET_CAM_TRIGG_DIST:
    case MAV_CMD_DO_FENCE_ENABLE:
    case MAV_CMD_DO_PARACHUTE:
    case MAV_CMD_DO_GRIPPER:
    case MAV_CMD_DO_SET_CAM_TRIGG_INTERVAL:
        return Place::HasNone;
    default:
        return Place::Unknown;
    }
}

/// The _INT frames are other names of the same ones
uint8_t plainFrame(uint8_t frame)
{
    switch (frame) {
    case MAV_FRAME_GLOBAL_INT: return MAV_FRAME_GLOBAL;
    case MAV_FRAME_GLOBAL_RELATIVE_ALT_INT: return MAV_FRAME_GLOBAL_RELATIVE_ALT;
    case MAV_FRAME_GLOBAL_TERRAIN_ALT_INT: return MAV_FRAME_GLOBAL_TERRAIN_ALT;
    default: return frame;
    }
}

bool sameFrame(const MissionItem &a, const MissionItem &b)
{
    const uint8_t one = plainFrame(a.frame), other = plainFrame(b.frame);
    const auto none = [](uint8_t frame) { return frame == MAV_FRAME_MISSION || frame == MAV_FRAME_GLOBAL; };
    return one == other || (placeOf(a.command) == Place::HasNone && none(one) && none(other));
}

bool isVertex(uint16_t command)
{
    return command == MAV_CMD_NAV_FENCE_POLYGON_VERTEX_INCLUSION || command == MAV_CMD_NAV_FENCE_POLYGON_VERTEX_EXCLUSION;
}

/// Where MAVLink says that NaN stands for "not given"
bool mayBeNan(uint16_t command, size_t param)
{
    switch (command) {
    case MAV_CMD_NAV_WAYPOINT:
    case MAV_CMD_NAV_LOITER_UNLIM:
    case MAV_CMD_NAV_LOITER_TURNS:
    case MAV_CMD_NAV_LOITER_TIME:
    case MAV_CMD_NAV_LAND:
    case MAV_CMD_NAV_TAKEOFF:
    case MAV_CMD_NAV_VTOL_TAKEOFF:
        return param == 3;
    case MAV_CMD_NAV_VTOL_LAND:
        return param == 2 || param == 3;
    case MAV_CMD_DO_SET_ACTUATOR:
        return true;
    default:
        return false;
    }
}

std::string itemProblem(uint8_t autopilot, MissionPart part, const MissionItem &item)
{
    if (!missionPartHas(part, item.command)) {
        return "the command " + std::to_string(item.command) + " does not belong there";
    }
    for (size_t i = 0; i < item.params.size(); ++i) {
        if (!std::isfinite(item.params[i]) && !(std::isnan(item.params[i]) && mayBeNan(item.command, i))) {
            return "param" + std::to_string(i + 1) + " is not a number";
        }
    }
    if (!std::isfinite(item.z)) {
        return "the altitude is not a number";
    }
    const uint8_t frame = plainFrame(item.frame);
    const bool global = frame == MAV_FRAME_GLOBAL || frame == MAV_FRAME_GLOBAL_RELATIVE_ALT
        || (frame == MAV_FRAME_GLOBAL_TERRAIN_ALT && part == MissionPart::Mission && autopilot == MAV_AUTOPILOT_ARDUPILOTMEGA);
    const Place place = part == MissionPart::Mission ? placeOf(item.command) : Place::Has;
    if (place == Place::HasNone && frame == MAV_FRAME_GLOBAL) {
        return {};              // as ArduPilot gives it back
    }
    if (!(global && place != Place::HasNone) && !(frame == MAV_FRAME_MISSION && place != Place::Has)) {
        return "the frame " + std::to_string(item.frame) + " is not allowed for the command " + std::to_string(item.command);
    }
    if (global && (item.x < -900000000 || item.x > 900000000)) {
        return "the latitude is not between -90 and 90 degrees";
    }
    if (global && (item.y < -1800000000 || item.y > 1800000000)) {
        return "the longitude is not between -180 and 180 degrees";
    }
    return {};
}

bool near(double a, double b, double tolerance) { return std::abs(a - b) <= tolerance; }

} // namespace

double missionPositionScale(uint8_t frame)
{
    switch (plainFrame(frame)) {
    case MAV_FRAME_MISSION:
        return 1;
    case MAV_FRAME_LOCAL_NED:
    case MAV_FRAME_LOCAL_ENU:
    case MAV_FRAME_LOCAL_OFFSET_NED:
    case MAV_FRAME_BODY_NED:
    case MAV_FRAME_BODY_OFFSET_NED:
    case MAV_FRAME_BODY_FRD:
    case MAV_FRAME_LOCAL_FRD:
    case MAV_FRAME_LOCAL_FLU:
        return 1e4;
    default:
        return 1e7;
    }
}

const char *missionPartName(MissionPart part)
{
    switch (part) {
    case MissionPart::Mission: return "mission";
    case MissionPart::Fence: return "fence";
    case MissionPart::Rally: return "rally";
    }
    return "";
}

bool homeIsItem0(uint8_t autopilot, MissionPart part) { return part == MissionPart::Mission && autopilot == MAV_AUTOPILOT_ARDUPILOTMEGA; }

int missionItemNumber(uint8_t autopilot, MissionPart part, int seq) { return homeIsItem0(autopilot, part) ? seq : seq + 1; }

MissionItems missionToVehicle(uint8_t autopilot, MissionItems mission, const MissionItem &home)
{
    for (MissionItem &item : mission) {
        if (placeOf(item.command) == Place::HasNone) {
            item.frame = MAV_FRAME_MISSION;
        }
    }
    if (homeIsItem0(autopilot, MissionPart::Mission)) {
        mission.insert(mission.begin(), home);
        return mission;
    }
    for (MissionItem &item : mission) {
        if (item.command == MAV_CMD_DO_JUMP) {
            item.params[0] -= 1;
        }
    }
    return mission;
}

MissionItems missionFromVehicle(uint8_t autopilot, MissionItems items)
{
    if (homeIsItem0(autopilot, MissionPart::Mission)) {
        if (!items.empty()) {
            items.erase(items.begin());
        }
        return items;
    }
    for (MissionItem &item : items) {
        if (item.command == MAV_CMD_DO_JUMP) {
            item.params[0] += 1;
        }
    }
    return items;
}

uint32_t missionId(const MissionItems &items)
{
    uint32_t crc = 0;           // CRC32 without the usual inversions
    const auto add = [&crc](const auto &value) {
        uint8_t bytes[sizeof(value)];
        std::memcpy(bytes, &value, sizeof(value));      // PX4 and all of our computers are little endian
        for (const uint8_t byte : bytes) {
            crc ^= byte;
            for (int bit = 0; bit < 8; ++bit) {
                crc = (crc >> 1) ^ (crc & 1 ? 0xEDB88320u : 0u);
            }
        }
    };
    for (const MissionItem &item : items) {
        add(item.frame);
        add(item.command);
        add(item.autocontinue);
        for (const float &param : item.params) {
            add(param);
        }
        add(item.x);
        add(item.y);
        add(item.z);
    }
    return crc;
}

bool missionPartHas(MissionPart part, uint16_t command)
{
    const bool fence = command == MAV_CMD_NAV_FENCE_RETURN_POINT || isVertex(command) || command == MAV_CMD_NAV_FENCE_CIRCLE_INCLUSION
        || command == MAV_CMD_NAV_FENCE_CIRCLE_EXCLUSION;
    const bool rally = command == MAV_CMD_NAV_RALLY_POINT;
    return part == MissionPart::Fence ? fence : part == MissionPart::Rally ? rally : !fence && !rally;
}

std::string missionProblem(uint8_t autopilot, const MissionPlan &plan)
{
    const auto problem = findMissionProblem(autopilot, plan);
    return problem ? std::string(missionPartName(problem->part)) + ": " + problem->why : std::string();
}

std::optional<MissionProblem> findMissionProblem(uint8_t autopilot, const MissionPlan &plan)
{
    const auto text = [](MissionPart part, size_t index, const std::string &why) {
        return MissionProblem{part, int(index) + 1, "#" + std::to_string(index + 1) + ": " + why};
    };
    for (const MissionPart part : kMissionParts) {
        const size_t most = UINT16_MAX - (homeIsItem0(autopilot, part) ? 1 : 0);         // MISSION_COUNT has 16 bits: 65536 would be 0, and that erases
        if (plan[part].size() > most) {
            return text(part, most, "there cannot be more than " + std::to_string(most) + " items");
        }
        for (size_t i = 0; i < plan[part].size(); ++i) {
            if (const std::string why = itemProblem(autopilot, part, plan[part][i]); !why.empty()) {
                return text(part, i, why);
            }
        }
    }
    for (size_t i = 0; i < plan.mission.size(); ++i) {
        const float target = plan.mission[i].params[0];
        if (plan.mission[i].command == MAV_CMD_DO_JUMP && !(target >= 1 && target <= float(plan.mission.size()) && target == std::trunc(target))) {
            return text(MissionPart::Mission, i, "it jumps to an item that is not in the mission");
        }
    }
    for (size_t i = 0; i < plan.fence.size();) {
        const MissionItem &first = plan.fence[i];
        if (!isVertex(first.command)) {
            ++i;
            continue;
        }
        const float corners = first.params[0];
        if (!(corners >= 3 && corners == std::trunc(corners))) {
            return text(MissionPart::Fence, i, "a polygon needs 3 points or more");
        }
        if (corners > float(plan.fence.size() - i)) {
            return text(MissionPart::Fence, i, "the polygon has fewer points than it says");
        }
        for (const size_t end = i + size_t(corners), start = i; i < end; ++i) {
            if (plan.fence[i].command != first.command || plan.fence[i].params[0] != corners) {
                return text(MissionPart::Fence, i, "it does not belong to the polygon that begins at #" + std::to_string(start + 1));
            }
        }
    }
    return {};
}

MissionCompared compareMission(uint8_t autopilot, MissionPart part, const MissionItems &sent, const MissionItems &has)
{
    MissionCompared result;
    if (sent.size() != has.size()) {
        result.other = "the vehicle has " + std::to_string(has.size()) + " items and not " + std::to_string(sent.size());
        return result;
    }
    for (size_t i = 0; i < sent.size(); ++i) {
        const MissionItem &a = sent[i], &b = has[i];
        const int number = int(i) + 1;
        // ArduPilot keeps whole metres of a rally point
        const bool metres = part == MissionPart::Rally && autopilot == MAV_AUTOPILOT_ARDUPILOTMEGA && !near(a.z, b.z, 0.02) && b.z == std::trunc(a.z);
        const char *const other = a.command != b.command ? "command" : !sameFrame(a, b) ? "frame"
            : !near(a.x, b.x, 2) || !near(a.y, b.y, 2) ? "position" : !near(a.z, b.z, 0.02) && !metres ? "altitude" : nullptr;
        if (other) {
            result.other = "#" + std::to_string(number) + " has another " + other;
            result.changed.clear();
            return result;
        }
        for (size_t param = 0; param < a.params.size(); ++param) {
            const float one = a.params[param], two = b.params[param];
            if (!(std::isnan(one) && std::isnan(two)) && !near(one, two, 1e-3)) {
                result.changed.push_back({number, "param" + std::to_string(param + 1), one, two});
            }
        }
        if (part == MissionPart::Mission && a.autocontinue != b.autocontinue) {        // it means nothing in the other parts, and comes back as 0
            result.changed.push_back({number, "autocontinue", float(a.autocontinue), float(b.autocontinue)});
        }
        if (metres) {
            result.changed.push_back({number, "z", a.z, b.z});
        }
    }
    return result;
}

} // namespace dh
