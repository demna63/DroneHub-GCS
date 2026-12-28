#pragma once

#include <bitset>
#include <cstdint>

namespace dh {

/// Counts the lost messages of one sender by their sequence number (0 to 255, then 0 again).
/// A message that comes late is not lost, and one that comes twice counts once.
class Sequence
{
public:
    void add(uint8_t number);
    /// After a break nobody knows how often the number went round: the next one is a new start. The totals stay
    void restart() { _started = false; }

    uint64_t received() const { return _received; }
    uint64_t lost() const { return _lost; }

private:
    void _start(uint8_t number);

    static constexpr int kWindow = 128;     ///< farther ahead than this is behind
    static constexpr int kRestart = 16;     ///< so many old numbers in a row: the sender has started again

    std::bitset<256> _missing;
    uint64_t _received = 0;
    uint64_t _lost = 0;
    int _old = 0;
    uint8_t _last = 0;
    bool _started = false;
};

} // namespace dh
