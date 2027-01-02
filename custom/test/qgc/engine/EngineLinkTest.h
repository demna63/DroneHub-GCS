#pragma once

#include "UnitTest.h"

#include <memory>

class EngineHost;
class EngineLinks;

/// The links of the app through its engine (EngineLinks), with real sockets and a small vehicle at the other end
class EngineLinkTest : public UnitTest
{
    Q_OBJECT

protected slots:
    void init() override;
    void cleanup() override;

private slots:
    void _aPortForLaterIsTakenByNobody();
    void _switchedOffQgcMakesTheLinks();
    void _bothSeeTheVehicle();
    void _oneHeartbeatASecondAndNumbersWithoutAGap();
    void _heartbeatEndsWhenTheScreenHangs();
    void _noHeartbeatWhenItIsSwitchedOff();
    void _deafIsNotLost();
    void _twoAddressesNoCommandTwice();
    void _notForTheEngineYet_data();
    void _notForTheEngineYet();
    void _disconnectFreesThePort();
    void _endsWithTheEngineStopped();
    void _tcpBreaksAndComesBack();
    void _tcpThatIsNotThereEnds();
    void _hostWithPort0IsSaidOnce();
    void _forwardingIsNoWayToAVehicle();
    void _signedMessagesAreSaid();
    void _signingCannotBeSwitchedOn();
    void _changedSystemIdNeedsARestart();
    void _errorIsSaidAndNothingGoesTheOldWay();
    void _commandThatIsNotSentIsSaid();
    void _streamThatIsNotSentIsSaidOnce();
    void _afterAnErrorTheEmergencyStopSaysThatItIsNotSent();
    void _anEmergencyStopThatTheEngineComesToTooLateIsNotSent();
    void _whatTheEngineItselfHasStaysOnTheScreen();
    void _everyMessageOfTheAppIsKnown();
    void _unknownMessageIsSaid();
    void _whatOnlyTheEngineMaySendIsNoticed();
    void _openedBeforeTheStartIsNoLinkOfQgc();
    void _tcpIsLostOnceAndBackOnce();
    void _seenIsNotCalledGood();
    void _cameraIsNoVehicle();
    void _switchedLinkIsSaidAndTheOldOneStaysInTheList();
    void _wayIsChosenByHand();
    void _twoAddressesAreSaid();
    void _twoVehiclesOfOneNumberAreSaid();
    void _afterAnErrorTheVehicleIsLost();
    void _qgcCallsALinkLostWhenTheEngineSaysNothing();
    void _whatASilentEngineSaidLastIsNotShown();
    void _anAppThatStandsStillDoesNotBlameTheEngine();

private:
    void _engineOn();

    std::unique_ptr<EngineHost> _host;
    std::unique_ptr<EngineLinks> _links;
    EngineLinks *_ofApp = nullptr;
};
