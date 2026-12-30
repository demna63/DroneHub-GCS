#pragma once

#include "BaseClasses/VehicleTestManualConnect.h"

#include <functional>

class MissionItem;

/// What the app makes of an answer of the vehicle: a confirmed parameter, a refused mission item, an answer that is late
class VehicleAnswerTest : public VehicleTestManualConnect
{
    Q_OBJECT

private slots:
    void init() override;
    void _confirmedInTheTypeOfTheVehicle();
    void _cancelledUploadHasAText();
    void _onlyCommandsThatTheVehicleTakes_data();
    void _onlyCommandsThatTheVehicleTakes();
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
    void _downloadThatIsBrokenOffTwiceAtAnItemThatCameBefore();
    void _downloadThatIsBrokenOffTwiceAtAnItemThatNeverCame();
    void _downloadThatIsAlwaysBrokenOff();
    void _downloadOfAnotherPlanThatIsRefusedAtOneItem_data();
    void _downloadOfAnotherPlanThatIsRefusedAtOneItem();
    void _downloadThatIsRefusedAtTheList();
    void _uploadThatIsRefusedAtTheCount();
    void _uploadThatIsRefusedInTheMiddle();
    void _lastAnswerIsLost_data();
    void _lastAnswerIsLost();
    void _lastAnswerIsLostAndTheVehicleHasOther_data();
    void _lastAnswerIsLostAndTheVehicleHasOther();
    void _lastAnswerIsLostAndNothingCanBeRead();
    void _lastAnswerIsLostAndOneItemDiffers_data();
    void _lastAnswerIsLostAndOneItemDiffers();
    void _noAnswerAndNoReadBackFails();
    void _noAnswerAndAnotherPlanFails();
    void _oldAcceptedAfterTheLastItem();
    void _oldAcceptedAndTheLastItemIsWantedAgain();
    void _oldAcceptedAndTheLastItemIsRefused();
    void _secondUploadAsksOnlyForTheNumber();
    void _answerThatWaitsInTheAppIsNoSilence();
    void _silenceAfterTheAppWasBusyStillEnds();
    void _answerAfterInProgressIsWaitedFor_data();
    void _answerAfterInProgressIsWaitedFor();
    void _silenceAfterInProgressIsSaidAsItIs_data();
    void _silenceAfterInProgressIsSaidAsItIs();
    void _modeOfPx4ThatDoesNotChangeIsSaid_data();
    void _modeOfPx4ThatDoesNotChangeIsSaid();

private:
    void _sendAndBeBusy(MAV_CMD command);
    static QStringList _saidSince(qsizetype before);
    void _connectAndUpload(int count = 3);
    void _loadBrokenOff(QList<int> &after, const std::function<void()> &then = {});
    void _connectAndWait(MAV_AUTOPILOT autopilot);
    void _answer(MAV_MISSION_RESULT result);
    void _count(int count);
    void _request(int seq);
    void _whenAllHasArrived(int items, const std::function<void()> &then);
    void _replaceInVehicle(int seq, int command, int frame, float param1, double lat, float alt);
    QList<MissionItem*> _items(int count);
    QList<MissionItem*> _threeItems() { return _items(3); }
};
