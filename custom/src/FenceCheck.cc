#include "FenceCheck.h"

#include "Fact.h"
#include "GeoFenceManager.h"
#include "LinkConfiguration.h"
#include "LinkInterface.h"
#include "MissionManager.h"
#include "MultiVehicleManager.h"
#include "ParameterManager.h"
#include "RallyPointManager.h"
#include "Vehicle.h"
#include "VehicleLinkManager.h"

FenceCheck::FenceCheck(QObject *parent)
    : QObject(parent)
{
    _every.setInterval(kEveryMsecs);
    connect(&_every, &QTimer::timeout, this, [this]() {
        if (_vehicle && !_vehicle->armed()) {
            _check(true);
        }
    });
    _soon.setInterval(kSoonMsecs);
    _soon.setSingleShot(true);
    connect(&_soon, &QTimer::timeout, this, &FenceCheck::check);
}

void FenceCheck::init()
{
    MultiVehicleManager *const vehicles = MultiVehicleManager::instance();
    connect(vehicles, &MultiVehicleManager::activeVehicleChanged, this, &FenceCheck::_watch);
    _watch(vehicles->activeVehicle());
}

void FenceCheck::_watch(Vehicle *vehicle)
{
    if (_vehicle) {
        disconnect(_vehicle->parameterManager(), nullptr, this, nullptr);
        disconnect(_vehicle, nullptr, this, nullptr);
    }
    if (_manager) {
        disconnect(_manager, nullptr, this, nullptr);
    }
    if (_total) {
        disconnect(_total, nullptr, this, nullptr);
    }
    _soon.stop();
    _every.stop();
    _vehicle = vehicle;
    _manager = vehicle ? vehicle->geoFenceManager() : nullptr;
    _total = nullptr;
    _set(QString(), false);
    if (!vehicle) {
        return;
    }

    connect(_manager, &GeoFenceManager::vehicleChecked, this, &FenceCheck::_done);
    // After each of them the app expects something else in the vehicle
    connect(_manager, &GeoFenceManager::loadComplete, &_soon, qOverload<>(&QTimer::start));
    connect(_manager, &GeoFenceManager::removeAllComplete, &_soon, qOverload<>(&QTimer::start));
    connect(_manager, &GeoFenceManager::sendComplete, &_soon, qOverload<>(&QTimer::start));
    connect(vehicle, &Vehicle::armedChanged, this, &FenceCheck::check);
    connect(vehicle->parameterManager(), &ParameterManager::parametersReadyChanged, this, &FenceCheck::_watchTotal);
    _watchTotal();
    _every.start();
    _soon.start();
}

void FenceCheck::_watchTotal()
{
    ParameterManager *const parameters = _vehicle->parameterManager();
    const QString name = QStringLiteral("FENCE_TOTAL");
    if (_total || !parameters->parametersReady() || !parameters->parameterExists(ParameterManager::defaultComponentId, name)) {
        return;
    }
    _total = parameters->getParameter(ParameterManager::defaultComponentId, name);
    connect(_total, &Fact::rawValueChanged, &_soon, qOverload<>(&QTimer::start));
}

void FenceCheck::checkBeforeArm()
{
    if (_vehicle) {
        emit armIsAsked(_vehicle->id());
    }
    check();
}

void FenceCheck::_check(bool onlyCount)
{
    if (!_vehicle || !_manager || !_manager->supported() || !_vehicle->initialPlanRequestComplete()
            || _vehicle->vehicleLinkManager()->communicationLost()) {
        return;
    }
    const SharedLinkInterfacePtr link = _vehicle->vehicleLinkManager()->primaryLink().lock();
    if (!link || link->linkConfiguration()->isHighLatency()) {
        return;
    }
    // The vehicle may refuse a second transfer, and the ones of the user go first
    if (_vehicle->missionManager()->inProgress() || _vehicle->rallyPointManager()->inProgress() || !_manager->checkVehicle(onlyCount)) {
        _soon.start();
    }
}

void FenceCheck::_done(int result)
{
    switch (result) {
    case GeoFenceManager::CheckSame:
        _set(QString(), false);
        break;
    case GeoFenceManager::CheckNoneInVehicle:
        _set(tr("There is no geofence in the vehicle any more. Upload the plan again"), false);
        break;
    case GeoFenceManager::CheckOtherInVehicle:
        _set(tr("The geofence in the vehicle is not the one of the app any more. Look at the map or upload the plan again"), false);
        break;
    default:
        _set(_warning, true);
        break;
    }
    emit checked();
}

void FenceCheck::_set(const QString &warning, bool failed)
{
    if (warning == _warning && failed == _failed) {
        return;
    }
    _warning = warning;
    _failed = failed;
    emit changed();
}
