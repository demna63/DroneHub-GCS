#pragma once

#include "EnginePlansFixture.h"

/// Plans go to the vehicle through the engine, and the app says the same about it as when its own PlanManager had sent them
class EnginePlansUploadTest : public EnginePlansFixture
{
    Q_OBJECT

private slots:
    void _uploadsTheSameAsTheOldWay_data();
    void _uploadsTheSameAsTheOldWay();
    void _showsWhatTheVehicleHas_data();
    void _showsWhatTheVehicleHas();
    void _theOtherPartsStay();
    void _erasingOnePartLeavesTheOthers();
    void _fenceIsReadBackOnce();
};
