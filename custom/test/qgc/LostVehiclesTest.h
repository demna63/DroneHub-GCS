#pragma once

#include "BaseClasses/VehicleTestManualConnect.h"

/// The last position of a vehicle whose link closed in flight
class LostVehiclesTest : public VehicleTestManualConnect
{
    Q_OBJECT

private slots:
    void init() override;
    void _armedVehicleStaysOnTheMap();
    void _disarmedVehicleLeavesNothing();
    void _comesBack();
    void _clear();

private:
    void _connectAndArm();
};
