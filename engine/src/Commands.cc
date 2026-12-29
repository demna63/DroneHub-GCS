#include "Commands.h"

namespace dh {

Commands::Commands(Engine &engine, RoundTrip &roundTrip, std::function<Time()> now)
    : _engine(engine), _roundTrip(roundTrip), _now(now), _sender(engine, roundTrip, now)
{
}
Commands::~Commands() = default;
void Commands::disarm(uint8_t, Done done) { done({}); }
void Commands::setMode(uint8_t, std::string_view, Done done) { done({}); }
std::vector<Mode> Commands::modes(uint8_t) const { return {}; }
void Commands::tick() { _sender.tick(); }

} // namespace dh
