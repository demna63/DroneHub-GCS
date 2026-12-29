#include "RoundTrip.h"

namespace dh {

RoundTrip::RoundTrip(Engine &engine, std::function<Time()> now) : RoundTrip(engine, Config(), std::move(now)) {}
RoundTrip::RoundTrip(Engine &engine, Config config, std::function<Time()> now) : _engine(engine), _config(config), _now(std::move(now)) {}
RoundTrip::~RoundTrip() = default;
void RoundTrip::begin(uint8_t) {}
void RoundTrip::end(uint8_t) {}
std::optional<RoundTrip::Duration> RoundTrip::measured(uint8_t) const { return {}; }
RoundTrip::Duration RoundTrip::wait(uint8_t, int) const { return {}; }
bool RoundTrip::slow(uint8_t) const { return false; }
void RoundTrip::tick() {}

} // namespace dh
