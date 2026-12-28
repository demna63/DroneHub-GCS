#include "Params.h"

namespace dh {

struct Params::Table {};

Params::Params(Engine &engine, std::function<Time()> now) : Params(engine, Config(), std::move(now)) {}
Params::Params(Engine &engine, Config config, std::function<Time()> now) : _engine(engine), _config(config), _now(std::move(now)) {}
Params::~Params() = default;
void Params::load(uint8_t) {}
Params::Status Params::status(uint8_t) const { return {}; }
Params::List Params::list(uint8_t) const { return {}; }
void Params::read(uint8_t, const std::string &, std::function<void(const ReadResult &)>) {}
void Params::tick() {}

} // namespace dh
