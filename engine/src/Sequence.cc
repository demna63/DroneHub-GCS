#include "Sequence.h"

namespace dh {

void Sequence::_start(uint8_t number)
{
    _missing.reset();
    _last = number;
    _old = 0;
    _started = true;
    ++_received;
}

void Sequence::add(uint8_t number)
{
    if (!_started) {
        _start(number);
        return;
    }
    const uint8_t ahead = uint8_t(number - _last);
    if (ahead > 0 && ahead < kWindow) {
        for (uint8_t skipped = uint8_t(_last + 1); skipped != number; ++skipped) {
            _missing.set(skipped);
            ++_lost;
        }
        _missing.reset(number);         // of the last round
        _last = number;
        _old = 0;
        ++_received;
    } else if (_missing.test(number)) {
        _missing.reset(number);
        _old = 0;
        --_lost;
        ++_received;
    } else if (++_old >= kRestart) {
        _start(number);
    }
}

} // namespace dh
