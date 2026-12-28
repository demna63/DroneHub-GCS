#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <vector>

#include "Messages.h"

namespace dh {

/// Finds the MAVLink messages (1 and 2) in a stream of bytes. One for each link: it keeps what is not complete yet.
/// After a broken message it looks for the next one inside of it, so a wrong length costs no good message.
/// A signature is read over, not checked.
class Decoder
{
public:
    using Sink = std::function<void(const mavlink_message_t &)>;

    void feed(std::span<const uint8_t> data, const Sink &sink);
    void reset();

    uint64_t skippedBytes() const { return _skipped; }      ///< that belonged to no message

private:
    std::vector<uint8_t> _candidate;        ///< the bytes since the start of the message that is being read
    mavlink_message_t _buffer{};
    mavlink_status_t _status{};
    uint64_t _skipped = 0;
};

} // namespace dh
