#include "BatteryState.h"

#include <algorithm>

namespace DroneHub {

namespace {
constexpr double kWorseAfter = 2.;      // s, one odd message is not a warning
constexpr double kBetterAfter = 10.;    // s
constexpr double kVoltageAfter = 10.;   // s, a full-throttle dip is shorter

bool known(double value) { return !std::isnan(value); }
}

int BatteryState::cellsFromFullVoltage(double voltage)
{
    if (!known(voltage) || voltage <= 0.) {
        return 0;
    }
    const double cells = voltage / 4.2;
    const double whole = std::round(cells);
    return (whole >= 1. && whole <= 28. && std::abs(cells - whole) / whole <= 0.02) ? static_cast<int>(whole) : 0;
}

BatteryState::Stage BatteryState::stageOf(const Sample &sample)
{
    int stage = std::clamp(sample.vehicleStage, static_cast<int>(Good), static_cast<int>(Empty));
    if (known(sample.percent)) {
        const int byPercent = sample.percent <= kEmptyPercent ? Empty
                            : sample.percent <= kDangerousPercent ? Dangerous
                            : sample.percent <= kCriticalPercent ? Critical
                            : sample.percent <= kLowPercent ? Low : Good;
        stage = std::max(stage, byPercent);
    }
    return static_cast<Stage>(stage);
}

BatteryState::Stage BatteryState::stageOfVoltage(const Sample &sample)
{
    if (!known(sample.voltage) || sample.cells <= 0 || sample.voltage < 0.5) {
        return Good;
    }
    const double cell = sample.voltage / sample.cells;
    return cell <= 3.2 ? Critical : cell <= 3.4 ? Low : Good;
}

BatteryState::Mismatch BatteryState::_mismatchOf(const Sample &sample) const
{
    if (!known(sample.percent) || !known(sample.voltage) || sample.voltage < 0.5) {
        return Agree;
    }
    if (sample.cells > 0) {
        const double cell = sample.voltage / sample.cells;
        if (sample.percent <= 25. && cell >= 3.95) {
            return FullVoltage;
        }
        if (sample.percent >= 70. && cell <= (sample.armed ? 3.45 : 3.6)) {
            return LowVoltage;
        }
        return Agree;
    }
    // Unknown pack: every chemistry loses more than 3 % of its voltage on the way from full to empty
    const double used = _startPercent - sample.percent;
    if (used >= 40. && sample.voltage > _startVoltage * (1. - 0.03 * used / 100.)) {
        return FullVoltage;
    }
    return Agree;
}

void BatteryState::update(const Sample &sample, double seconds)
{
    if (known(sample.percent) && known(sample.voltage) && sample.voltage >= 0.5
            && (!known(_startPercent) || sample.percent > _startPercent)) {
        _startPercent = sample.percent;     // first reading or another pack
        _startVoltage = sample.voltage;
    }

    const Stage byVoltage = stageOfVoltage(sample);
    _voltageHeld = byVoltage > Good ? _voltageHeld + seconds : 0.;
    const Stage stage = std::max(stageOf(sample), _voltageHeld >= kVoltageAfter ? byVoltage : Good);
    if (stage == _stage) {
        _stageHeld = 0.;
    } else {
        _stageHeld += seconds;
        if (_stageHeld >= (stage > _stage ? kWorseAfter : kBetterAfter)) {
            _stage = stage;
            _stageHeld = 0.;
        }
    }

    const Mismatch mismatch = _mismatchOf(sample);
    if (mismatch == _mismatch) {
        _mismatchHeld = 0.;
    } else {
        _mismatchHeld += seconds;
        if (_mismatchHeld >= kVoltageAfter) {
            _mismatch = mismatch;
            _mismatchHeld = 0.;
        }
    }
}

} // namespace DroneHub
