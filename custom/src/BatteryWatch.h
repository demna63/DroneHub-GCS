#pragma once

#include <QtCore/QElapsedTimer>
#include <QtCore/QHash>
#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QTimer>

#include "BatteryState.h"

class BatteryFactGroup;
class Vehicle;

/// Warns the pilot about a running-down battery by itself: the vehicle says nothing when its own battery failsafe
/// is off or has no threshold (ArduPilot BATT_FS_*_ACT, BATT_LOW_VOLT...). It speaks for every armed vehicle and
/// feeds BatteryAlertCard.qml for the active one. It never commands the vehicle.
///
/// Main thread only: vehicles and their facts live there. Read once a second, no work per MAVLink message.
class BatteryWatch : public QObject
{
    Q_OBJECT

    Q_PROPERTY(int     stage        READ stage          NOTIFY changed)     ///< DroneHub::BatteryState::Stage of the worst battery
    Q_PROPERTY(bool    critical     READ critical       NOTIFY changed)
    Q_PROPERTY(bool    alert        READ alert          NOTIFY changed)     ///< armed, low and not acknowledged at this stage
    Q_PROPERTY(QString title        READ title          NOTIFY changed)
    Q_PROPERTY(QString mismatchText READ mismatchText   NOTIFY changed)     ///< empty when percentage and voltage agree
    Q_PROPERTY(int     startLimit   READ startLimit     NOTIFY changed)     ///< percent needed to start
    Q_PROPERTY(bool    startBlocked READ startBlocked   NOTIFY changed)     ///< on the ground with an almost empty battery
    Q_PROPERTY(bool    failsafeOff  READ failsafeOff    NOTIFY changed)     ///< known to do nothing about a low battery

public:
    explicit BatteryWatch(QObject *parent = nullptr);

    void init();

    int     stage() const { return _shown.stage; }
    bool    critical() const { return _shown.stage >= DroneHub::BatteryState::Critical; }
    bool    alert() const { return _shown.alert; }
    QString title() const { return _shown.title; }
    QString mismatchText() const { return _shown.mismatchText; }
    bool    failsafeOff() const { return _shown.failsafeOff; }
    bool    startBlocked() const { return _shown.startBlocked; }
    int     startLimit() const { return _shown.startLimit; }

    /// The same for any vehicle
    Q_INVOKABLE bool blocksStart(int vehicleId) const { return _vehicles.value(vehicleId).startBlocked; }

    /// Hides the card until the battery gets worse
    Q_INVOKABLE void acknowledge();

signals:
    void changed();

private:
    struct Watched {
        QHash<uint, DroneHub::BatteryState> batteries;
        int acknowledged = 0;
        int spoken = 0;
        qint64 spokenAt = 0;
        bool startBlocked = false;
    };
    struct Shown {
        int stage = 0;
        bool alert = false;
        bool failsafeOff = false;
        bool startBlocked = false;
        int startLimit = 0;
        QString title;
        QString mismatchText;
        bool operator==(const Shown &other) const = default;
    };

    void _check();
    Shown _checkVehicle(Vehicle *vehicle, double seconds);
    void _speak(Vehicle *vehicle, Watched &watched, int stage, bool vehicleSaysSo);

    static int _cells(Vehicle *vehicle, uint batteryId);
    static bool _failsafeOff(Vehicle *vehicle, uint batteryId);
    static bool _goingHome(const Vehicle *vehicle);

    QTimer _timer;
    QElapsedTimer _clock;
    qint64 _lastCheck = 0;
    QHash<int, Watched> _vehicles;      ///< by vehicle id
    Shown _shown;
};
