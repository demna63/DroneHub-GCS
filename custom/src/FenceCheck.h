#pragma once

#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QTimer>

class Fact;
class GeoFenceManager;
class Vehicle;

/// Compares the geofence in the active vehicle with the one that the app has sent or read last, and keeps the difference
/// on the screen (VehicleHealthIndicator.qml, GuidedActionConfirm.qml). An autopilot can lose a geofence after it has
/// accepted it, and arming with the RC transmitter goes past the app: so it looks by itself, not only before "Arm".
/// It only warns. It never blocks or delays arming.
///
/// Main thread only. It reads the geofence when the vehicle arms and when FENCE_TOTAL changes. On the ground it asks every
/// 30 s only for the number of items: a slow radio could not carry a big geofence that often. ArduCopter 4.7.3 does not
/// send MISSION_CURRENT.fence_id, which would tell every change without a question.
class FenceCheck : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString  warning READ warning    NOTIFY changed)     ///< Stays until the geofence is right again; empty: no difference known
    Q_PROPERTY(bool     failed  READ failed     NOTIFY changed)     ///< The last check got no answer

public:
    explicit FenceCheck(QObject *parent = nullptr);

    void init();

    QString warning() const { return _warning; }
    bool failed() const { return _failed; }

    /// Returns at once, the result comes with checked()
    Q_INVOKABLE void check() { _check(false); }
    /// The question whether to fly is shown now
    Q_INVOKABLE void checkBeforeArm();

signals:
    void changed();
    void checked();
    /// Before the check of the geofence begins. Our engine reads the whole plan then, and the geofence with it (CustomPlugin)
    void armIsAsked(int vehicleId);

private:
    void _check(bool onlyCount);
    void _watch(Vehicle *vehicle);
    void _watchTotal();
    void _done(int result);
    void _set(const QString &warning, bool failed);

    static constexpr int kEveryMsecs = 30000;
    /// ArduPilot sets FENCE_TOTAL first and erases up to 100 ms later. Also the wait while another transfer goes on.
    static constexpr int kSoonMsecs = 1000;

    QPointer<Vehicle> _vehicle;
    QPointer<GeoFenceManager> _manager;
    QPointer<Fact> _total;
    QTimer _every;
    QTimer _soon;
    QString _warning;
    bool _failed = false;
};
