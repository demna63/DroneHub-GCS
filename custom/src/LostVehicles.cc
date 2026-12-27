#include "LostVehicles.h"

#include "Fact.h"
#include "MultiVehicleManager.h"
#include "Vehicle.h"
#include "VehicleLinkManager.h"

LostVehicle::LostVehicle(Vehicle *vehicle, const QDateTime &lastData, QObject *parent)
    : QObject(parent)
    , _vehicleId(vehicle->id())
    , _coordinate(vehicle->coordinate())
    , _heading(vehicle->heading()->rawValue().toDouble())
    , _time(lastData.toString(QStringLiteral("HH:mm:ss")))
{
    const Fact *const altitude = vehicle->altitudeRelative();
    if (!qIsNaN(altitude->rawValue().toDouble())) {
        _altitude = altitude->cookedValueString() + QLatin1Char(' ') + altitude->cookedUnits();
    }
}

LostVehicles::LostVehicles(QObject *parent)
    : QObject(parent)
    , _vehicles(new QmlObjectListModel(this))
{
}

void LostVehicles::init()
{
    MultiVehicleManager *const manager = MultiVehicleManager::instance();
    connect(manager, &MultiVehicleManager::vehicleAdded, this, &LostVehicles::_watch);
    connect(manager, &MultiVehicleManager::vehicleRemoved, this, &LostVehicles::_removed);
    for (int i = 0; i < manager->vehicles()->count(); i++) {
        if (Vehicle *const vehicle = manager->vehicles()->value<Vehicle*>(i)) {
            _watch(vehicle);
        }
    }
}

void LostVehicles::_watch(Vehicle *vehicle)
{
    const int id = vehicle->id();
    connect(vehicle->vehicleLinkManager(), &VehicleLinkManager::communicationLostChanged, this, [this, id](bool lost) {
        if (lost) {
            _silentSince.insert(id, QDateTime::currentDateTime());
        } else {
            _silentSince.remove(id);
        }
    });
    connect(vehicle, &Vehicle::coordinateChanged, this, [this, id](const QGeoCoordinate &coordinate) {
        if (coordinate.isValid()) {
            _forget(id);
        }
    });
}

void LostVehicles::_removed(Vehicle *vehicle)
{
    // QGC deletes it a moment later; nothing it still says may take the place off the map again
    disconnect(vehicle, nullptr, this, nullptr);
    disconnect(vehicle->vehicleLinkManager(), nullptr, this, nullptr);
    const QDateTime lastData = _silentSince.take(vehicle->id());
    if (!vehicle->armed() || !vehicle->coordinate().isValid()) {
        return;
    }
    _forget(vehicle->id());
    _vehicles->append(new LostVehicle(vehicle, lastData.isValid() ? lastData : QDateTime::currentDateTime(), this));
    _setAlert(true);
}

void LostVehicles::_forget(int vehicleId)
{
    for (int i = _vehicles->count() - 1; i >= 0; i--) {
        LostVehicle *const lost = _vehicles->value<LostVehicle*>(i);
        if (lost && lost->vehicleId() == vehicleId) {
            (void) _vehicles->removeAt(i);
            lost->deleteLater();
        }
    }
    if (_vehicles->count() == 0) {
        _setAlert(false);
    }
}

void LostVehicles::show()
{
    _setAlert(_vehicles->count() > 0);
}

void LostVehicles::clear()
{
    _setAlert(false);
    while (_vehicles->count() > 0) {
        _vehicles->removeAt(_vehicles->count() - 1)->deleteLater();
    }
}

void LostVehicles::_setAlert(bool alert)
{
    if (alert != _alert) {
        _alert = alert;
        emit alertChanged();
    }
}
