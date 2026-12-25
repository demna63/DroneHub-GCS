#pragma once

#include <cmath>
#include <limits>

namespace DroneHub {

/// Judges one battery from what the vehicle reports, without help from the vehicle's own failsafe.
/// No QGC dependency, see custom/test/tst_BatteryState.cc.
class BatteryState
{
public:
    /// How bad it is. The pilot is told again at every step.
    enum Stage { Good = 0, Low = 1, Critical = 2, Dangerous = 3, Empty = 4 };

    enum Mismatch {
        Agree = 0,
        FullVoltage,    ///< the percentage says nearly empty, the voltage nearly full
        LowVoltage      ///< the percentage says nearly full, the voltage nearly empty: the dangerous one
    };

    struct Sample {
        double percent = std::numeric_limits<double>::quiet_NaN();
        double voltage = std::numeric_limits<double>::quiet_NaN();
        int cells = 0;          ///< 0 = unknown
        int vehicleStage = 0;   ///< what the vehicle itself says, as a Stage
        bool armed = false;     ///< a working motor pulls the voltage down
    };

    /// Same limit as the red battery in the toolbar
    static constexpr double kLowPercent = 25.;
    static constexpr double kCriticalPercent = 10.;
    static constexpr double kDangerousPercent = 5.;
    static constexpr double kEmptyPercent = 1.;

    void update(const Sample &sample, double seconds);

    Stage stage() const { return _stage; }
    Mismatch mismatch() const { return _mismatch; }

    static Stage stageOf(const Sample &sample);
    static Stage stageOfVoltage(const Sample &sample);
    /// Number of LiPo cells behind the voltage of a full pack (4.2 V each), 0 if it is not a multiple
    static int cellsFromFullVoltage(double voltage);

private:
    Mismatch _mismatchOf(const Sample &sample) const;

    Stage _stage = Good;
    Mismatch _mismatch = Agree;
    double _stageHeld = 0.;
    double _voltageHeld = 0.;
    double _mismatchHeld = 0.;
    double _startPercent = std::numeric_limits<double>::quiet_NaN();
    double _startVoltage = std::numeric_limits<double>::quiet_NaN();
};

} // namespace DroneHub
