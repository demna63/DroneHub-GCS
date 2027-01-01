#pragma once

#include "BaseClasses/VehicleTestManualConnect.h"

/// What ParameterManager makes of the news of a ParameterTransfer. Without the engine: the test gives the news itself
class ParameterTransferTest : public VehicleTestManualConnect
{
    Q_OBJECT

protected slots:
    void init() override;
    void cleanup() override;

private slots:
    void _threeStates();
    void _partThenWhole();
    void _nothingCame();
    void _askedAgainOnlyDisarmed();
    void _goneAndBack();
    void _anotherType();
    void _onlyFromTheStore();
    void _onlyTheAutopilot();
    void _refusedWriteShowsWhatTheVehicleHas();
    void _laterEditIsNotUndone();
    void _nothingIsSent();
    void _oldOnesAreNotBelieved();
    void _oldOnesAreSaidToBeOld();
    void _everyAnswerSaysIt();
};
