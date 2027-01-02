#pragma once

#include "VehicleConfigUITestBase.h"

/// The switches of the generated setup pages that decide themselves what on and off mean (toggleCheckbox)
class ConfigSwitchesUITest : public VehicleConfigUITestBase
{
    Q_OBJECT

private slots:
    void _failsafeSwitchesShowTheVehicle_data();
    void _failsafeSwitchesShowTheVehicle();
    void _switchedOnAgainItDoesTheSame_data();
    void _switchedOnAgainItDoesTheSame();
};
