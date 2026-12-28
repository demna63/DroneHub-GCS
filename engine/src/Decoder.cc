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
        // Else noise costs up to 255 bytes of reading for each of its bytes. The checksum of a message that is not known
        // cannot be checked, so it would be dropped in the end anyway. The length says nothing with MAVLink 2: there zeros
        // at the end are cut off, and a newer vehicle may have added fields
        const size_t header = second ? MAVLINK_NUM_HEADER_BYTES : MAVLINK_CORE_HEADER_MAVLINK1_LEN + 1;
        if (left < header) {
            break;
        }
        const uint32_t id = second ? uint32_t(start[7] | start[8] << 8 | start[9] << 16) : start[5];
        const mavlink_msg_entry_t *const entry = mavlink_get_msg_entry(id);
        if (!entry || (!second && (start[1] < entry->min_msg_len || start[1] > entry->max_msg_len))) {
            ++at;
            ++_skipped;
            continue;
        }
        const size_t length = start[1] + MAVLINK_NUM_CHECKSUM_BYTES
            + header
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
