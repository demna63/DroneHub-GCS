#include "MissionItem.h"

namespace dh {

const char *missionPartName(MissionPart) { return ""; }
bool homeIsItem0(uint8_t, MissionPart) { return false; }
int missionItemNumber(uint8_t, MissionPart, int seq) { return seq; }
MissionItems missionToVehicle(uint8_t, MissionItems mission, const MissionItem &) { return mission; }
MissionItems missionFromVehicle(uint8_t, MissionItems items) { return items; }
uint32_t missionId(const MissionItems &) { return 0; }
bool missionPartHas(MissionPart, uint16_t) { return true; }
std::string missionProblem(uint8_t, const MissionPlan &) { return {}; }
MissionCompared compareMission(uint8_t, MissionPart, const MissionItems &, const MissionItems &) { return {}; }

} // namespace dh
