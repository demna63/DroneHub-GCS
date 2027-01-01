#pragma once

#include "EnginePlansFixture.h"

/// The plans of a vehicle, read by the engine and shown by the app as if its own PlanManager had read them
class EnginePlansTest : public EnginePlansFixture
{
    Q_OBJECT

private slots:
    void _offKeepsTheOldWay();
    void _readsTheSameAsTheOldWay_data();
    void _readsTheSameAsTheOldWay();
    void _anOldAnswerEndsNothing();
    void _currentItemIsMarked();
    void _missionChangedInTheVehicle();
    void _geoFenceChangedInTheVehicle();
    void _geoFenceIsOnlyCounted_data();
    void _geoFenceIsOnlyCounted();
    void _aCountGivesWayToTheUser();
    void _aCountGivesWayToAnotherPart();
    void _aCountWithoutAnAnswerIsAFailedCheck();
    void _aCountEndsAsFailedWhenTheEngineStops();
    void _theQuestionReadsThePlanOnce_data();
    void _theQuestionReadsThePlanOnce();
    void _everyReasonHasAGeorgianText();
};
