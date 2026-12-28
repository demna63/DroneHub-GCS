#include "Tcp.h"
namespace dh {
struct Tcp::Session {};
Tcp::Tcp(asio::io_context &loop, std::string host, uint16_t port, std::chrono::milliseconds timeout) : _loop(loop), _host(std::move(host)), _port(port), _timeout(timeout) {}
Tcp::~Tcp() = default;
void Tcp::open(Handler &) { (void) _loop; (void) _port; (void) _timeout; }
bool Tcp::send(std::span<const uint8_t>, Peer) { return false; }
void Tcp::close() {}
} // namespace dh
