#pragma once

#include <QtCore/QHash>
#include <QtCore/QDeadlineTimer>
#include <QtCore/QString>

/// What the app wanted to send and the engine did not. The pilot has to read it: whoever has pressed the emergency stop believes
/// that the motors stand
struct EngineUnsent
{
    enum class Why { TwoAddresses, SameId, NoVehicle, LinkClosed, UnknownMessage, Refused, NotRunning, NotAnswering };

    Why why = Why::NotRunning;
    int vehicle = 0;                    ///< 0: to all
    quint32 message = 0;
    int command = 0;                    ///< MAV_CMD, or 0
    /// The pilot has asked for it. Else the app has by itself, or it is one of a stream, as the sticks are
    bool asked = false;
    bool emergencyStop = false;

    QString text() const;
};

/// Which of them the pilot reads. For the thread of the screen
class EngineUnsentTexts
{
public:
    void say(const EngineUnsent &unsent);

private:
    QHash<QString, QDeadlineTimer> _quiet;      ///< by text: until when it is not said again
};
