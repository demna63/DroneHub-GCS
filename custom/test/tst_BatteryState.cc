#include "BatteryState.h"

#include <QtTest/QtTest>

using DroneHub::BatteryState;

class TestBatteryState : public QObject
{
    Q_OBJECT

private:
    static BatteryState::Sample sample(double percent, double voltage, int cells = 0, bool armed = true)
    {
        BatteryState::Sample s;
        s.percent = percent;
        s.voltage = voltage;
        s.cells = cells;
        s.armed = armed;
        return s;
    }
    static void run(BatteryState &state, const BatteryState::Sample &s, int seconds)
    {
        for (int i = 0; i < seconds; i++) {
            state.update(s, 1.);
        }
    }

private slots:
    void cells()
    {
        QCOMPARE(BatteryState::cellsFromFullVoltage(12.6), 3);
        QCOMPARE(BatteryState::cellsFromFullVoltage(12.8), 3);
        QCOMPARE(BatteryState::cellsFromFullVoltage(50.4), 12);
        QCOMPARE(BatteryState::cellsFromFullVoltage(14.4), 0);  // 4 cells of LiFePO4
        QCOMPARE(BatteryState::cellsFromFullVoltage(0.), 0);
        QCOMPARE(BatteryState::cellsFromFullVoltage(qQNaN()), 0);
    }

    void everyStageIsReached()
    {
        BatteryState state;
        run(state, sample(26, 12.3), 5);
        QCOMPARE(state.stage(), BatteryState::Good);
        run(state, sample(19, 12.3), 3);
        QCOMPARE(state.stage(), BatteryState::Low);
        run(state, sample(10, 12.3), 3);
        QCOMPARE(state.stage(), BatteryState::Critical);
        run(state, sample(4, 12.3), 3);
        QCOMPARE(state.stage(), BatteryState::Dangerous);
        run(state, sample(0, 12.3), 3);
        QCOMPARE(state.stage(), BatteryState::Empty);
    }

    void oneOddMessageIsIgnored()
    {
        BatteryState state;
        run(state, sample(80, 12.3), 3);
        run(state, sample(0, 12.3), 1);
        run(state, sample(80, 12.3), 3);
        QCOMPARE(state.stage(), BatteryState::Good);
    }

    void vehicleKnowsBetter()
    {
        BatteryState state;
        BatteryState::Sample s = sample(60, 12.3);
        s.vehicleStage = BatteryState::Critical;
        run(state, s, 3);
        QCOMPARE(state.stage(), BatteryState::Critical);
    }

    void voltageCountsWhenItStaysLow()
    {
        BatteryState state;
        run(state, sample(90, 9.5, 3), 5);
        run(state, sample(90, 11.4, 3), 2);
        run(state, sample(90, 9.5, 3), 5);
        QCOMPARE(state.stage(), BatteryState::Good);
        run(state, sample(90, 9.5, 3), 10);
        QCOMPARE(state.stage(), BatteryState::Critical);
    }

    void nothingKnown()
    {
        BatteryState state;
        run(state, sample(qQNaN(), qQNaN()), 30);
        run(state, sample(qQNaN(), 0.), 30);
        QCOMPARE(state.stage(), BatteryState::Good);
        QCOMPARE(state.mismatch(), BatteryState::Agree);
    }

    void emptyByPercentFullByVoltage()
    {
        BatteryState state;
        run(state, sample(0, 12.3, 3), 15);
        QCOMPARE(state.mismatch(), BatteryState::FullVoltage);
        run(state, sample(0, 10.9, 3), 15);
        QCOMPARE(state.mismatch(), BatteryState::Agree);
    }

    void fullByPercentEmptyByVoltage()
    {
        BatteryState state;
        run(state, sample(100, 10.6, 3, false), 15);
        QCOMPARE(state.mismatch(), BatteryState::LowVoltage);
    }

    void sameWithoutTheNumberOfCells()
    {
        BatteryState state;
        run(state, sample(100, 12.6), 5);
        run(state, sample(0, 12.3), 15);
        QCOMPARE(state.mismatch(), BatteryState::FullVoltage);
    }

    void healthyDischargeIsQuiet()
    {
        // Resting voltage of a LiPo cell, 6 cells, minus 0.1 V of load each
        const QList<QPair<double, double>> curve = { {100, 4.2}, {80, 4.02}, {60, 3.87}, {40, 3.8}, {20, 3.73}, {10, 3.69} };
        for (const int cells : { 0, 6 }) {
            BatteryState state;
            for (const auto &[percent, cell] : curve) {
                run(state, sample(percent, 6 * (cell - 0.1), cells), 20);
                QCOMPARE(state.mismatch(), BatteryState::Agree);
            }
        }
    }
};

QTEST_APPLESS_MAIN(TestBatteryState)
#include "tst_BatteryState.moc"
