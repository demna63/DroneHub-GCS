#pragma once

#include "BaseClasses/VehicleTestManualConnect.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QList>
#include <QtCore/QPair>

/// A takeoff of PX4 whose commands or answers are lost (#226). PX4 goes into the mode Takeoff first and takes off with the
/// next arming, whoever arms: a takeoff that breaks off must not leave it there
class QTimer;

class Px4TakeoffTest : public VehicleTestManualConnect
{
    Q_OBJECT

private slots:
    void init() override;
    void cleanup() override;
    void _allArrives();
    void _answerIsLost();
    void _answerIsLostAndTheModeComesLater();
    void _commandIsLost();
    void _commandIsLostInTheModeTakeoff();
    void _modeIsSeenTooLate();
    void _takeoffIsRefused();
    void _armIsLost();
    void _theWaitForArmingIsWhole();
    void _armIsRefused();
    void _answerToArmIsLost();
    void _armedByAnotherBeforeHold();
    void _anotherModeBeforeHold();
    void _armedByTheUserBeforeHold();
    void _armedByAnotherBetweenTheTries();
    void _anotherModeBetweenTheTries();
    void _holdIsLost();
    void _whatIsSaidWithLand_data();
    void _whatIsSaidWithLand();
    void _theUserChoosesAnotherMode_data();
    void _theUserChoosesAnotherMode();
    void _acceptedAfterTheUserHasChosen();
    void _aTakeoffThatGoesOnIsSaid();
    void _commandComesLate_data();
    void _commandComesLate();
    void _commandComesLateAfterHold();
    void _takeoffOfAnotherMuchLater();

private:
    /// What becomes of a command: it arrives or not, and its answer (none: lost)
    struct Fate {
        bool arrives = true;
        bool answered = true;
        MAV_RESULT result = MAV_RESULT_ACCEPTED;
    };

    void _connect();
    void _fromTheApp(const QByteArray &bytes);
    bool _handled(const mavlink_message_t &message);
    void _setModeInVehicle(uint32_t mode);
    void _takeOff();
    QString _takeoffMode();
    int _sent(int command) const;
    QStringList _said(qsizetype since) const;
    void _sayOften(QTimer &timer);
    qint64 _when(int command) const;

    Fate _takeoff;
    Fate _arm;
    int _modesToLose = 0;               ///< so many SET_MODE of the app are lost
    int _takeoffModeAfterMs = 0;        ///< the mode Takeoff is there so long after the command
    QList<QPair<int, qint64>> _log;     ///< what the app has sent: command or kSetMode, and when
    QElapsedTimer _clock;
};
