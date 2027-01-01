#pragma once

#include "BaseClasses/VehicleTestManualConnect.h"

class Fact;

/// The way from a number on a setup page to the parameter in the vehicle, on every parameter of the
/// simulated PX4 and ArduPilot vehicles.
class StagedParametersTest : public VehicleTestManualConnect
{
    Q_OBJECT

private slots:
    void init() override;
    void _textKeepsTheValue_data();
    void _textKeepsTheValue();
    void _smallestChangeIsNotLost_data();
    void _smallestChangeIsNotLost();
    void _writtenValueIsInTheVehicle_data();
    void _writtenValueIsInTheVehicle();
    void _lostAckIsRepeated();
    void _noAckStopsTheRun();
    void _unansweredWriteKeepsTheVehicleValue();
    void _rejectionStopsTheRun();
    void _nothingIsWrittenWhileArmed();
    void _gainsAreWrittenInFlight();
    void _otherChangesWaitForTheGround();
    void _largeStepsWaitForTheGround();
    /// Needs a simulator: DRONEHUB_TEST_UDP=14550, see tools/check-params-sitl.py
    void _realAutopilot();

private:
    void _setArmed(bool armed);
    Fact *_fact(const QString &name) const;
    void _firmwares();
    QList<Fact*> _facts() const;
    /// A valid value next to the present one, raw; invalid when there is none
    static QVariant _neighbour(const Fact *fact);
    static bool _sameRaw(const Fact *fact, const QVariant &a, const QVariant &b);
    QVariant _readFromVehicle(Fact *fact) const;
};
