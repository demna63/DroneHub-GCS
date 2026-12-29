#include "CommandSender.h"

namespace dh {

struct CommandSender::Known {};

CommandSender::CommandSender(Engine &engine, RoundTrip &roundTrip, std::function<Time()> now)
    : CommandSender(engine, roundTrip, Config(), std::move(now))
{
}
CommandSender::CommandSender(Engine &engine, RoundTrip &roundTrip, Config config, std::function<Time()> now)
    : _engine(engine), _roundTrip(roundTrip), _config(config), _now(std::move(now))
{
}
CommandSender::~CommandSender() = default;
void CommandSender::send(Order, Done done) { done({}); }
bool CommandSender::open(uint8_t, uint16_t) const { return false; }
void CommandSender::tick() {}
bool CommandSender::onlyOnce(const Order &) { return false; }

} // namespace dh
