#include "Decoder.h"

namespace dh {
void Decoder::feed(std::span<const uint8_t>, const Sink &) { (void) _buffer; (void) _status; }
void Decoder::reset() {}
} // namespace dh
