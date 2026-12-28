#pragma once

#include "BaseClasses/VehicleTestManualConnect.h"

class MissionItem;

/// What the app makes of an answer of the vehicle: a confirmed parameter, a refused mission item, an answer that is late
class VehicleAnswerTest : public VehicleTestManualConnect
{
    Q_OBJECT

private slots:
    void init() override;
    void _confirmedInTheTypeOfTheVehicle();
    void _refusedItemHasTheNumberOfThePlan_data();
    void _refusedItemHasTheNumberOfThePlan();
    void _errorForARepeatedItemOvertakesTheAnswer_data();
    void _errorForARepeatedItemOvertakesTheAnswer();
    void _errorWithoutAnotherAnswer();
    void _oldAcceptedIsNoAnswerToAnUpload();
    void _oldAcceptedIsNoAnswerToADownload();
    void _downloadThatTheVehicleBreaksOff();
    void _breakOffOvertakesTheCount();
    void _breakOffBeforeTheFirstItem();
    void _repeatedCountBeforeTheListIsReadAgain();
    void _oldErrorBeforeTheFirstItem();
    void _downloadThatIsRefusedAtOneItem();
    void _downloadThatIsRefusedAtTheList();
    void _uploadThatIsRefusedAtTheCount();
    void _uploadThatIsRefusedInTheMiddle();

private:
    void _connectAndUpload();
    void _connectAndWait(MAV_AUTOPILOT autopilot);
    void _answer(MAV_MISSION_RESULT result);
    void _count(int count);
    QList<MissionItem*> _threeItems();
};
