#include "BatteryWatch.h"

#include "AppSettings.h"
#include "AudioOutput.h"
#include "BatteryFactGroupListModel.h"
#include "Fact.h"
#include "MultiVehicleManager.h"
#include "ParameterManager.h"
#include "QGCMAVLink.h"
#include "QmlObjectListModel.h"
#include "SettingsManager.h"
#include "Vehicle.h"
#include "VehicleLinkManager.h"

#include <QtCore/QSet>

#include <algorithm>
#include <optional>

using DroneHub::BatteryState;

namespace {
constexpr int kIntervalMs = 1000;
constexpr qint64 kRepeatMs = 30000;
constexpr int kChecklistPercent = 40;   // PreFlightBatteryCheck.qml: "Please recharge", no way past it

int stageFromVehicle(int chargeState)
{
    switch (chargeState) {
    case MAV_BATTERY_CHARGE_STATE_LOW:
        return BatteryState::Low;
    case MAV_BATTERY_CHARGE_STATE_CRITICAL:
        return BatteryState::Critical;
    case MAV_BATTERY_CHARGE_STATE_EMERGENCY:
    case MAV_BATTERY_CHARGE_STATE_FAILED:
        return BatteryState::Dangerous;
    default:
        return BatteryState::Good;
    }
}

/// Also one that may be old (ParameterManager::parametersCurrent): what is made of it here is only a warning, and to lose the number
/// of the cells or "the failsafe is off" with the link, in flight, would take a warning away
std::optional<double> parameter(Vehicle *vehicle, const QString &name)
{
    ParameterManager *const manager = vehicle->parameterManager();
    if (!manager || !manager->parametersReady() || !manager->parameterExists(ParameterManager::defaultComponentId, name)) {
        return std::nullopt;
    }
    return manager->getParameter(ParameterManager::defaultComponentId, name)->rawValue().toDouble();
}
}

BatteryWatch::BatteryWatch(QObject *parent)
    : QObject(parent)
{
    _timer.setInterval(kIntervalMs);
    connect(&_timer, &QTimer::timeout, this, &BatteryWatch::_check);
}

void BatteryWatch::init()
{
    _clock.start();
    _lastCheck = 0;
    _timer.start();
}

int BatteryWatch::_cells(Vehicle *vehicle, uint batteryId)
{
    if (vehicle->px4Firmware()) {
        return static_cast<int>(parameter(vehicle, QStringLiteral("BAT%1_N_CELLS").arg(batteryId + 1)).value_or(0.));
    }
    // ArduPilot has no number of cells, only the voltage of the full pack that drives the motors
    if (vehicle->apmFirmware() && batteryId == 0) {
        for (const char *const name : { "MOT_BAT_VOLT_MAX", "Q_M_BAT_VOLT_MAX" }) {
            if (const auto full = parameter(vehicle, QString::fromLatin1(name)); full && *full > 0.) {
                return BatteryState::cellsFromFullVoltage(*full);
            }
        }
    }
    return 0;
}

bool BatteryWatch::_failsafeOff(Vehicle *vehicle, uint batteryId)
{
    if (vehicle->px4Firmware()) {
        const auto action = parameter(vehicle, QStringLiteral("COM_LOW_BAT_ACT"));
        return action && *action == 0.;
    }
    if (!vehicle->apmFirmware()) {
        return false;
    }
    const QString prefix = batteryId == 0 ? QStringLiteral("BATT_") : QStringLiteral("BATT%1_").arg(batteryId + 1);
    // Without the parameters there is nothing to claim
    const auto works = [vehicle, &prefix](const QString &action, const QString &level) -> std::optional<bool> {
        const auto act = parameter(vehicle, prefix + action);
        const auto volt = parameter(vehicle, prefix + level + QStringLiteral("_VOLT"));
        const auto mah = parameter(vehicle, prefix + level + QStringLiteral("_MAH"));
        if (!act || !volt || !mah) {
            return std::nullopt;
        }
        return *act != 0. && (*volt > 0. || *mah > 0.);
    };
    const auto low = works(QStringLiteral("FS_LOW_ACT"), QStringLiteral("LOW"));
    const auto critical = works(QStringLiteral("FS_CRT_ACT"), QStringLiteral("CRT"));
    return low && critical && !*low && !*critical;
}

bool BatteryWatch::_goingHome(const Vehicle *vehicle)
{
    const QString mode = vehicle->flightMode();
    return vehicle->landing()
        || (!mode.isEmpty() && (mode == vehicle->rtlFlightMode() || mode == vehicle->smartRTLFlightMode() || mode == vehicle->landFlightMode()));
}

void BatteryWatch::_check()
{
    const qint64 now = _clock.elapsed();
    // After a sleep of the computer one message must not count for an hour
    const double seconds = std::min((now - _lastCheck) / 1000., 2. * kIntervalMs / 1000.);
    _lastCheck = now;

    MultiVehicleManager *const manager = MultiVehicleManager::instance();
    QmlObjectListModel *const vehicles = manager->vehicles();
    Shown shown;
    QSet<int> present;
    for (int i = 0; i < vehicles->count(); i++) {
        Vehicle *const vehicle = vehicles->value<Vehicle *>(i);
        if (!vehicle) {
            continue;
        }
        present.insert(vehicle->id());
        const Shown one = _checkVehicle(vehicle, seconds);
        if (vehicle == manager->activeVehicle()) {
            shown = one;
        }
    }
    _vehicles.removeIf([&present](const QHash<int, Watched>::iterator &entry) { return !present.contains(entry.key()); });

    if (!(shown == _shown)) {
        _shown = shown;
        emit changed();
    }
}

BatteryWatch::Shown BatteryWatch::_checkVehicle(Vehicle *vehicle, double seconds)
{
    Watched &watched = _vehicles[vehicle->id()];
    QmlObjectListModel *const batteries = vehicle->batteries();
    Shown shown;
    bool vehicleSaysSo = false;
    double lowestPercent = 100.;

    for (int i = 0; i < batteries->count(); i++) {
        BatteryFactGroup *const battery = batteries->value<BatteryFactGroup *>(i);
        if (!battery) {
            continue;
        }
        const uint id = battery->id()->rawValue().toUInt();
        BatteryState::Sample sample;
        sample.percent = battery->percentRemaining()->rawValue().toDouble();
        sample.voltage = battery->voltage()->rawValue().toDouble();
        sample.cells = _cells(vehicle, id);
        sample.vehicleStage = stageFromVehicle(battery->chargeState()->rawValue().toInt());
        sample.armed = vehicle->armed();

        BatteryState &state = watched.batteries[id];
        // With the link lost the last values say nothing about now
        if (!vehicle->vehicleLinkManager()->communicationLost()) {
            state.update(sample, seconds);
        }

        const QString voltage = qIsNaN(sample.voltage) ? QString() : QString::number(sample.voltage, 'f', 1) + QStringLiteral(" V");
        const QString percent = qIsNaN(sample.percent) ? QString() : QString::number(qRound(sample.percent)) + QStringLiteral(" %");
        if (shown.mismatchText.isEmpty() && state.mismatch() != BatteryState::Agree) {
            shown.mismatchText = state.mismatch() == BatteryState::FullVoltage
                ? tr("%1 does not fit %2: the pack looks nearly full. Check the battery capacity and the current sensor.").arg(percent, voltage)
                : tr("%1 does not fit %2: the pack looks nearly empty. Do not trust the percentage.").arg(percent, voltage);
        }
        if (!qIsNaN(sample.percent)) {
            lowestPercent = std::min(lowestPercent, sample.percent);
        }
        const QString value = percent.isEmpty() ? voltage : voltage.isEmpty() ? percent : percent + QStringLiteral(" · ") + voltage;
        if (shown.title.isEmpty()) {
            shown.title = tr("Battery: %1").arg(value);
        }
        if (state.stage() > shown.stage) {
            shown.stage = state.stage();
            shown.failsafeOff = _failsafeOff(vehicle, id);
            vehicleSaysSo = sample.vehicleStage >= state.stage();
            shown.title = (state.stage() >= BatteryState::Critical ? tr("Battery critical: %1") : tr("Battery low: %1")).arg(value);
        }
    }

    // Force Arm is the way out when the percentage is wrong: once armed nothing is blocked
    const bool checklist = SettingsManager::instance()->appSettings()->useChecklist()->rawValue().toBool();
    shown.startLimit = checklist ? kChecklistPercent : static_cast<int>(BatteryState::kDangerousPercent) + 1;
    watched.startBlocked = !vehicle->armed() && (shown.stage >= BatteryState::Dangerous || (checklist && lowestPercent < kChecklistPercent));
    shown.startBlocked = watched.startBlocked;

    if (!vehicle->armed()) {
        // The next flight starts with a warning of its own
        watched.acknowledged = 0;
        watched.spoken = 0;
        return shown;
    }
    if (shown.stage < watched.acknowledged) {
        watched.acknowledged = shown.stage;
    }
    if (_goingHome(vehicle)) {
        return shown;
    }
    shown.alert = shown.stage > watched.acknowledged;
    _speak(vehicle, watched, shown.stage, vehicleSaysSo);
    return shown;
}

void BatteryWatch::_speak(Vehicle *vehicle, Watched &watched, int stage, bool vehicleSaysSo)
{
    const qint64 now = _clock.elapsed();
    const bool worse = stage > watched.spoken;
    const bool again = stage >= BatteryState::Critical && stage > watched.acknowledged && (now - watched.spokenAt) >= kRepeatMs;
    watched.spoken = stage;
    if (stage == BatteryState::Good || !(worse || again)) {
        return;
    }
    watched.spokenAt = now;
    if (worse && vehicleSaysSo) {
        return;     // Vehicle::_handleBatteryStatus has just said it
    }
    QString text = stage >= BatteryState::Critical ? tr("Battery critical. Return now.") : tr("Battery low");
    if (MultiVehicleManager::instance()->vehicles()->count() > 1) {
        text = tr("Vehicle %1").arg(vehicle->id()) + QStringLiteral(". ") + text;
    }
    AudioOutput::instance()->say(text);
}

void BatteryWatch::acknowledge()
{
    Vehicle *const vehicle = MultiVehicleManager::instance()->activeVehicle();
    if (!vehicle || !_vehicles.contains(vehicle->id())) {
        return;
    }
    _vehicles[vehicle->id()].acknowledged = _shown.stage;
    if (_shown.alert) {
        _shown.alert = false;
        emit changed();
    }
}
