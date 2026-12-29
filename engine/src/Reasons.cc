#include "Reasons.h"

namespace dh {

// Does nothing yet: the tests come first
Reasons::Reasons(Engine &engine, Check check, std::function<Time()> now) : Reasons(engine, std::move(check), Config(), std::move(now)) {}
Reasons::Reasons(Engine &engine, Check check, Config config, std::function<Time()> now)
    : _engine(engine), _askForChecks(std::move(check)), _config(config), _now(std::move(now)) {}
Reasons::~Reasons() = default;
int Reasons::watch(uint8_t) { return ++_last; }
void Reasons::refused(int, Found) {}
void Reasons::drop(int) {}
void Reasons::tick() {}

} // namespace dh
