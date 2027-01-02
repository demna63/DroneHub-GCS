#pragma once

#include "UnitTest.h"

#include <memory>

class EngineCommands;
class EngineHost;
class EngineLinks;

/// To arm, to disarm and to change the mode through the engine (EngineCommands): from what the screens of QGC call to what a small
/// ArduCopter at the other end of a real socket hears
class EngineCommandsTest : public UnitTest
{
    Q_OBJECT

protected slots:
    void init() override;
    void cleanup() override;

private slots:
    void _switchedOffQgcSends();
    void _armsOnceAfterTheCheck();
    void _disarmIsRepeated();
    void _refusalIsSaid();
    void _whatHasChangedIsAgreedToFirst();
    void _whatHasChangedDuringALossIsAskedUntilAgreed();
    void _howManyParametersAreReadIsShown();
    void _cancelledIsNotArmed();
    void _disarmEndsTheCheck();
    void _modeIsRepeatedOnlyByTheEngine();
    void _somethingNewerEndsTheRepetition();
    void _rawCommandsComeHereToo();
    void _byForceNothing();
    void _emergencyStopGoesTheOldWay();
    void _takeoff();
    void _refusedTakeoffLeavesItArmed_data();
    void _refusedTakeoffLeavesItArmed();
    void _mission();
    void _missionIsNotStartedInAnotherMode();
    void _aPartThatIsGoneIsAskedAbout();
    void _aPartThatIsGoneDoesNotHideAnotherReason();
    void _withoutItsMissionNothingIsStarted();
    void _theQuestionStaysWithItsVehicle();
    void _aPartThatIsGoneIsNotAskedAboutWhenMoreIsWrong();
    void _unknownModesNothingIsArmed();
    void _afterAnErrorNothingIsSent();
    void _whatTheEngineComesToTooLateIsNotGiven_data();
    void _whatTheEngineComesToTooLateIsNotGiven();
    void _whatWasSentBeforeAHangIsNotSentAgain_data();
    void _whatWasSentBeforeAHangIsNotSentAgain();
    void _nothingIsArmedAfterASleep();
    void _anEngineThatHungArmsNothingWhenItGoesOn();
    void _everyReasonHasAGeorgianText();

private:
    void _engineOn();

    std::unique_ptr<EngineHost> _host;
    std::unique_ptr<EngineLinks> _links;
    std::unique_ptr<EngineCommands> _commands;
    EngineLinks *_linksOfApp = nullptr;
    EngineCommands *_commandsOfApp = nullptr;
};
