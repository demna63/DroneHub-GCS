#pragma once

#include "BaseClasses/VehicleTestManualConnect.h"

/// What the app makes of an answer of the vehicle: a confirmed parameter, a refused mission item
class VehicleAnswerTest : public VehicleTestManualConnect
{
    Q_OBJECT

private slots:
    void init() override;
    void _confirmedInTheTypeOfTheVehicle();
    void _refusedItemHasTheNumberOfThePlan_data();
    void _refusedItemHasTheNumberOfThePlan();
};
