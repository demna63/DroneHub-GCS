#include "Missions.h"

namespace dh {

struct Missions::Table {};

Missions::Missions(Engine &engine, RoundTrip &roundTrip, std::function<Time()> now) : Missions(engine, roundTrip, Config(), std::move(now)) {}
Missions::Missions(Engine &engine, RoundTrip &roundTrip, Config config, std::function<Time()> now)
    : _engine(engine), _roundTrip(roundTrip), _config(config), _now(std::move(now)) {}
Missions::~Missions() = default;
void Missions::load(uint8_t) {}
Missions::Status Missions::status(uint8_t, Part) const { return {}; }
MissionPlan Missions::plan(uint8_t) const { return {}; }
std::optional<MissionItem> Missions::home(uint8_t) const { return {}; }
std::vector<Missions::Warning> Missions::warnings(uint8_t) const { return {}; }
void Missions::tick() {}

} // namespace dh
