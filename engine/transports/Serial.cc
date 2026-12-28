#include "Serial.h"
namespace dh {
struct Serial::Session {};
Serial::Serial(asio::io_context &loop, std::string device, unsigned baud) : _loop(loop), _device(std::move(device)), _baud(baud) {}
Serial::~Serial() = default;
void Serial::open(Handler &) { (void) _loop; (void) _baud; }
bool Serial::send(std::span<const uint8_t>, Peer) { return false; }
void Serial::close() {}
} // namespace dh
