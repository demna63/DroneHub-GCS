#pragma once

#include "BaseClasses/VehicleTestManualConnect.h"

#include <QtCore/QTemporaryDir>

#include <memory>

class EngineHost;
class EngineParams;
class ParamBridge;

/// The parameters of the app through the engine (EngineParams): engine and app talk to the same simulated vehicle
class EngineParamsTest : public VehicleTestManualConnect
{
    Q_OBJECT

public:
    explicit EngineParamsTest(QObject *parent = nullptr);
    ~EngineParamsTest() override;

protected slots:
    void init() override;
    void cleanup() override;

private slots:
    void _valuesAsTheAppHasThem_data();
    void _valuesAsTheAppHasThem();
    void _everyReasonHasAText();
    void _offKeepsTheOldWay();
    void _readsTheSameAsTheOldWay_data();
    void _readsTheSameAsTheOldWay();
    void _whatOthersChangeIsShown();
    void _lostIsOldAndThenNew();
    void _oneByItsName();
    void _unknownTypeIsSaid();
    void _writes_data();
    void _writes();
    void _failedWriteSaysWhy_data();
    void _failedWriteSaysWhy();
    void _armedInTheMiddle();
    void _gainInFlightAfterABreak_data();
    void _gainInFlightAfterABreak();
    void _manyWritesInARow();
    void _fileIsWritten();
    void _fileIsNotWrittenToAnArmedVehicle_data();
    void _fileIsNotWrittenToAnArmedVehicle();
    void _changesWaitForAFileThatIsBeingWritten();
    void _engineFailsWhileItWrites();
    void _vehicleGoesWhileItIsWritten();
    void _engineGoesBeforeTheVehicle();
    void _engineFails_data();
    void _engineFails();
    void _vehicleGoesWhileItIsRead();
    void _theNextVehicleWithTheSameNumber();

private:
    void _startEngine();
    /// Waits for the vehicle and the end of its first connection. Before: what the test does as soon as it is there
    void _connectWithEngine(MAV_AUTOPILOT autopilot);       ///< and all parameters are right
    void _connect(MAV_AUTOPILOT autopilot, const std::function<void()> &before = {});

    std::unique_ptr<QTemporaryDir> _store;
    std::unique_ptr<EngineHost> _host;
    std::unique_ptr<EngineParams> _params;
    std::unique_ptr<ParamBridge> _bridge;
};
