#include "Engine.h"

namespace dh {
struct Engine::Link {};
struct Engine::Known {};
Engine::Engine(Config config, std::function<Time()> now) : _now(std::move(now)), _config(config) {}
Engine::~Engine() = default;
Engine::LinkId Engine::addLink(std::unique_ptr<Transport>) { return 0; }
void Engine::removeLink(LinkId) {}
bool Engine::linkOpen(LinkId) const { return false; }
void Engine::tick() { (void) _lastId; }
bool Engine::send(const mavlink_message_t &) { return false; }
std::vector<Engine::Vehicle> Engine::vehicles() const { return {}; }
std::optional<Engine::Vehicle> Engine::vehicle(uint8_t) const { return {}; }
int Engine::listen(Filter, Listener) { return 0; }
void Engine::unlisten(int) {}
} // namespace dh
