#include "LinkLossMonitor.h"

#include "MultiVehicleManager.h"
#include "Vehicle.h"

LinkLossMonitor::LinkLossMonitor(QObject *parent)
    : QObject(parent)
{
    _timer.setInterval(1000);
    connect(&_timer, &QTimer::timeout, this, &LinkLossMonitor::_sample);
}

void LinkLossMonitor::init()
{
    MultiVehicleManager *const manager = MultiVehicleManager::instance();
    connect(manager, &MultiVehicleManager::activeVehicleChanged, this, &LinkLossMonitor::_restart);
    _restart(manager->activeVehicle());
}

void LinkLossMonitor::_restart(Vehicle *vehicle)
{
    _window.reset();
    _set(qQNaN());
    if (vehicle) {
        _timer.start();
    } else {
        _timer.stop();
    }
}

void LinkLossMonitor::_sample()
{
    const Vehicle *const vehicle = MultiVehicleManager::instance()->activeVehicle();
    if (!vehicle) {
        return;
    }
    _window.add(static_cast<qint64>(vehicle->mavlinkReceivedCount()), static_cast<qint64>(vehicle->mavlinkLossCount()));
    _set(_window.percent());
}

void LinkLossMonitor::_set(double lossPercent)
{
    if (qIsNaN(lossPercent) ? qIsNaN(_lossPercent) : lossPercent == _lossPercent) {
        return;
    }
    _lossPercent = lossPercent;
    emit lossPercentChanged();
}
