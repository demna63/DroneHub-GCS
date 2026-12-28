#include "Decoder.h"

#include <algorithm>

namespace dh {

void Decoder::feed(std::span<const uint8_t> data, const Sink &sink)
{
    _pending.insert(_pending.end(), data.begin(), data.end());
    size_t at = 0;
    while (at < _pending.size()) {
        const size_t left = _pending.size() - at;
        const uint8_t *const start = _pending.data() + at;
        const bool second = start[0] == MAVLINK_STX;
        if (!second && start[0] != MAVLINK_STX_MAVLINK1) {
            ++at;
            ++_skipped;
            continue;
        }
        if (left < 3) {
            break;
        }
        const uint8_t flags = second ? start[2] : 0;
        if (flags & ~MAVLINK_IFLAG_MASK) {          // nobody knows how such a message goes on
            ++at;
            ++_skipped;
            continue;
        }
        const size_t length = start[1] + MAVLINK_NUM_CHECKSUM_BYTES
            + (second ? MAVLINK_NUM_HEADER_BYTES : MAVLINK_CORE_HEADER_MAVLINK1_LEN + 1)
            + (flags & MAVLINK_IFLAG_SIGNED ? MAVLINK_SIGNATURE_BLOCK_LEN : 0);
        if (left < length) {
            break;
        }
        mavlink_message_t buffer{}, message{};
        mavlink_status_t status{}, ignored{};
        uint8_t result = MAVLINK_FRAMING_INCOMPLETE;
        for (size_t i = 0; i < length; ++i) {
            result = mavlink_frame_char_buffer(&buffer, &status, start[i], &message, &ignored);
        }
        if (result != MAVLINK_FRAMING_OK) {
            ++at;                                   // the next message may start inside of this one
            ++_skipped;
            continue;
        }
        at += length;
        sink(message);                              // may call reset()
    }
    _pending.erase(_pending.begin(), _pending.begin() + std::ptrdiff_t(std::min(at, _pending.size())));
}

void Decoder::reset()
{
    _pending.clear();
}

} // namespace dh
