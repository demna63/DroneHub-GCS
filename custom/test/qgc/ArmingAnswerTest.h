#pragma once

#include "BaseClasses/VehicleTestManualConnect.h"

#include <QtCore/QList>

/// Start of a mission or a takeoff: what the pilot reads must agree with what the vehicle has said about the arming (#273).
/// "Rejected" while the propellers begin to turn is the worst of all
class ArmingAnswerTest : public VehicleTestManualConnect
{
    Q_OBJECT

public:
    /// target: the ground station that the answer is for. 0: the vehicle does not say, as MockLink
    struct Later { int msecs; int result; int target = 0; };

private slots:
    void init() override;
    void cleanup() override;
    void _whatIsSaid_data();
    void _whatIsSaid();

private:
    void _connect(MAV_AUTOPILOT autopilot);
    void _fromTheApp(const QByteArray &bytes);
    bool _handled(const mavlink_message_t &message);
    void _saysArmed();
    void _answers(int result, int target);
    int _sent(int command) const;
    QStringList _said(qsizetype since) const;

    int _answer = MAV_RESULT_ACCEPTED;      ///< to the arming, -1: none
    QList<Later> _later;                    ///< what the vehicle answers after that
    int _armedAfterMs = 0;                  ///< the app hears so long after the command that the vehicle is armed, -1: never
    mavlink_heartbeat_t _heartbeat{};       ///< the last one of the vehicle
    QList<int> _commands;                   ///< what the app has sent
};
