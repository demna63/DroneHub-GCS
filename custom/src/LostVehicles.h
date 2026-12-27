#pragma once

#include <QtCore/QDateTime>
#include <QtCore/QHash>
#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtPositioning/QGeoCoordinate>

#include "QmlObjectListModel.h"

class Vehicle;

/// Where a vehicle was when its connection closed while it was armed. Shown on the map by the item at `url`
/// (QGCCorePlugin::customMapItems).
class LostVehicle : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString          url         READ url            CONSTANT)
    Q_PROPERTY(int              vehicleId   READ vehicleId      CONSTANT)
    Q_PROPERTY(QGeoCoordinate   coordinate  READ coordinate     CONSTANT)
    Q_PROPERTY(double           heading     READ heading        CONSTANT)   ///< degrees, NaN: unknown
    Q_PROPERTY(QString          altitude    READ altitude       CONSTANT)   ///< above home with its unit, empty: unknown
    Q_PROPERTY(QString          time        READ time           CONSTANT)   ///< of the last data

public:
    LostVehicle(Vehicle *vehicle, const QDateTime &lastData, QObject *parent);

    QString         url() const { return QStringLiteral("qrc:/Custom/imports/Custom/LostVehicleMapItem.qml"); }
    int             vehicleId() const { return _vehicleId; }
    QGeoCoordinate  coordinate() const { return _coordinate; }
    double          heading() const { return _heading; }
    QString         altitude() const { return _altitude; }
    QString         time() const { return _time; }

private:
    const int               _vehicleId;
    const QGeoCoordinate    _coordinate;
    const double            _heading;
    QString                 _altitude;
    const QString           _time;
};

/// QGC forgets a vehicle as soon as its last link closes (cable pulled, TCP server gone, radio unplugged), and the
/// place of a flying vehicle went with it. This keeps the last position of every vehicle that was armed then, until it
/// reports a position again or the user removes it.
///
/// Main thread only. Never commands the vehicle.
class LostVehicles : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QmlObjectListModel*  vehicles    READ vehicles   CONSTANT)           ///< of LostVehicle, newest last
    Q_PROPERTY(bool                 alert       READ alert      NOTIFY alertChanged)  ///< the card is on the screen

public:
    explicit LostVehicles(QObject *parent = nullptr);

    void init();

    QmlObjectListModel *vehicles() const { return _vehicles; }
    bool alert() const { return _alert; }

    /// Hides the card, the places stay on the map
    Q_INVOKABLE void acknowledge() { _setAlert(false); }
    /// Opens the card again
    Q_INVOKABLE void show();
    /// Takes all places off the map
    Q_INVOKABLE void clear();

signals:
    void alertChanged();

private:
    void _watch(Vehicle *vehicle);
    void _removed(Vehicle *vehicle);
    void _forget(int vehicleId);
    void _setAlert(bool alert);

    QmlObjectListModel *const   _vehicles;
    QHash<int, QDateTime>       _silentSince;   ///< by vehicle id, while the link is open but silent
    bool                        _alert = false;
};
