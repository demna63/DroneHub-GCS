#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "Messages.h"

namespace dh {

enum class MissionPart : uint8_t { Mission = MAV_MISSION_TYPE_MISSION, Fence = MAV_MISSION_TYPE_FENCE, Rally = MAV_MISSION_TYPE_RALLY };
constexpr std::array kMissionParts{MissionPart::Mission, MissionPart::Fence, MissionPart::Rally};
const char *missionPartName(MissionPart part);
/// x and y are so many times the degrees, or the metres of a local frame
double missionPositionScale(uint8_t frame);

struct MissionItem
{
    uint16_t command = 0;       ///< MAV_CMD
    uint8_t frame = 0;          ///< MAV_FRAME
    uint8_t autocontinue = 1;
    std::array<float, 4> params{};
    int32_t x = 0, y = 0;       ///< 1e-7 degrees
    float z = 0;
};
using MissionItems = std::vector<MissionItem>;

/// As the user counts: the first item after the home position is 1, also as the target of DO_JUMP
struct MissionPlan
{
    MissionItems mission, fence, rally;
    MissionItems &operator[](MissionPart part) { return part == MissionPart::Mission ? mission : part == MissionPart::Fence ? fence : rally; }
    const MissionItems &operator[](MissionPart part) const { return const_cast<MissionPlan &>(*this)[part]; }
};

/// ArduPilot has the home position as item 0 of the mission, so its numbers are the ones of the user. PX4 has none and
/// counts from 0
bool homeIsItem0(uint8_t autopilot, MissionPart part);
/// The number that the user reads for the one that the vehicle calls `seq`. 0: the home position
int missionItemNumber(uint8_t autopilot, MissionPart part, int seq);
/// As it is sent. A command without a position goes out with frame 2: ArduPilot gives it back with 0
MissionItems missionToVehicle(uint8_t autopilot, MissionItems mission, const MissionItem &home);
MissionItems missionFromVehicle(uint8_t autopilot, MissionItems items);

/// The opaque_id that PX4 gives a part, of the items as they were sent to it
uint32_t missionId(const MissionItems &items);

/// Whether the command may stand in this part
bool missionPartHas(MissionPart part, uint16_t command);

struct MissionProblem
{
    MissionPart part = MissionPart::Mission;
    int item = 0;               ///< as the user counts
    std::string why;            ///< with the number
};
/// What cannot be sent to this autopilot; empty when all can
std::optional<MissionProblem> findMissionProblem(uint8_t autopilot, const MissionPlan &plan);
/// The same as a text, with the name of the part
std::string missionProblem(uint8_t autopilot, const MissionPlan &plan);

struct MissionDifference
{
    int item = 0;               ///< as the user counts
    std::string field;          ///< param1 ... param4, autocontinue, z
    float sent = 0, has = 0;
};
struct MissionCompared
{
    std::string other;          ///< why it is another plan; empty: it is the one that was sent
    std::vector<MissionDifference> changed;         ///< by the vehicle
};
/// Both as the user counts
MissionCompared compareMission(uint8_t autopilot, MissionPart part, const MissionItems &sent, const MissionItems &has);

} // namespace dh
