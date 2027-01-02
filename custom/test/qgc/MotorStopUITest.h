#pragma once

#include "VehicleConfigUITestBase.h"

/// The motors page: a button that is held turns motors, and losing it in any way stops them
class MotorStopUITest : public VehicleConfigUITestBase
{
    Q_OBJECT

private slots:
    void _leavingThePageStops_data();
    void _leavingThePageStops();
};
