#include "StagedParameters.h"

#include <cmath>

#include "Fact.h"
#include "FactMetaData.h"
#include "MultiVehicleManager.h"
#include "ParameterManager.h"
#include "Vehicle.h"

StagedParameters::StagedParameters(QObject *parent)
    : QObject(parent)
{
    _guard.setSingleShot(true);
    _guard.setInterval(kGuardMs);
    connect(&_guard, &QTimer::timeout, this, &StagedParameters::_writeTimeout);
}

void StagedParameters::init()
{
    MultiVehicleManager *const manager = MultiVehicleManager::instance();
    connect(manager, &MultiVehicleManager::activeVehicleChanged, this, &StagedParameters::_activeVehicleChanged, Qt::UniqueConnection);
    _activeVehicleChanged(manager->activeVehicle());
}

void StagedParameters::_activeVehicleChanged(Vehicle *vehicle)
{
    if (vehicle == _vehicle) {
        return;
    }
    if (_vehicle) {
        disconnect(_vehicle->parameterManager(), nullptr, this, nullptr);
    }
    _guard.stop();
    _writing = false;
    _failed = false;
    _writtenNeedsReboot = false;
    _message.clear();
    while (!_entries.isEmpty()) {
        _remove(_entries.count() - 1);
    }
    _vehicle = vehicle;
    if (_vehicle) {
        connect(_vehicle->parameterManager(), &ParameterManager::_paramSetSuccess, this, &StagedParameters::_paramSetSuccess);
        connect(_vehicle->parameterManager(), &ParameterManager::_paramSetFailure, this, &StagedParameters::_paramSetFailure);
    }
    _notify();
}

QVariantList StagedParameters::changes() const
{
    QVariantList list;
    list.reserve(_entries.count());
    for (const Entry &entry : _entries) {
        if (entry.fact) {
            list.append(QVariantMap{
                { QStringLiteral("name"),  entry.fact->name() },
                { QStringLiteral("label"), entry.fact->shortDescription() },
                { QStringLiteral("from"),  _text(entry.fact, entry.from) },
                { QStringLiteral("to"),    _text(entry.fact, entry.to) },
                { QStringLiteral("error"), entry.error },
            });
        }
    }
    return list;
}

bool StagedParameters::rebootRequired() const
{
    for (const Entry &entry : _entries) {
        if (entry.fact && entry.fact->vehicleRebootRequired()) {
            return true;
        }
    }
    return _writtenNeedsReboot;
}

QString StagedParameters::set(Fact *fact, const QVariant &cookedValue)
{
    if (!fact || !_vehicle || _writing) {
        return tr("Not possible right now");
    }
    const QString error = fact->validate(cookedValue.toString(), false /* convertOnly */);
    if (!error.isEmpty()) {
        return error;
    }

    const qsizetype index = _indexOf(fact);
    const QVariant from = index >= 0 ? _entries.at(index).from : fact->cookedValue();
    _message.clear();
    _failed = false;
    if (_same(from, cookedValue)) {
        if (index >= 0) {
            _remove(index);
        }
    } else if (index >= 0) {
        _entries[index].to = cookedValue;
        _entries[index].error.clear();
    } else {
        Entry entry;
        entry.fact = fact;
        entry.from = from;
        entry.to = cookedValue;
        entry.connection = connect(fact, &Fact::vehicleUpdated, this, [this, fact]() { _vehicleValueChanged(fact); });
        _entries.append(entry);
    }
    _notify();
    return QString();
}

QVariant StagedParameters::value(Fact *fact) const
{
    if (!fact) {
        return QVariant();
    }
    const qsizetype index = _indexOf(fact);
    return index >= 0 ? _entries.at(index).to : fact->cookedValue();
}

bool StagedParameters::contains(Fact *fact) const
{
    return _indexOf(fact) >= 0;
}

void StagedParameters::discard(Fact *fact)
{
    const qsizetype index = _indexOf(fact);
    if (index >= 0 && !_writing) {
        _readBack(_entries.at(index));
        _remove(index);
        _message.clear();
        _failed = false;
        _notify();
    }
}

void StagedParameters::discardAll()
{
    if (_writing) {
        return;
    }
    while (!_entries.isEmpty()) {
        _readBack(_entries.last());
        _remove(_entries.count() - 1);
    }
    _message.clear();
    _failed = false;
    _writtenNeedsReboot = false;
    _notify();
}

void StagedParameters::write()
{
    if (_writing || _entries.isEmpty() || !_vehicle) {
        return;
    }
    for (Entry &entry : _entries) {
        entry.error.clear();
    }
    _writing = true;
    _failed = false;
    _written = 0;
    _message.clear();
    _writeNext();
}

void StagedParameters::_writeNext()
{
    // A Fact can disappear with a parameter reload
    while (!_entries.isEmpty() && !_entries.first().fact) {
        _entries.removeFirst();
    }
    if (_entries.isEmpty()) {
        _writing = false;
        _message = tr("Written and confirmed by the vehicle: %1").arg(_written);
        _notify();
        return;
    }
    if (!_vehicle) {
        _stop(tr("The vehicle is gone"));
        return;
    }
    if (_vehicle->armed()) {
        _stop(tr("Not written: the vehicle is armed"));
        return;
    }

    _notify();
    _guard.start();
    // Forced: after a failed attempt the Fact can already hold this value although the vehicle does not
    Fact *const fact = _entries.first().fact;
    fact->forceSetRawValue(fact->metaData()->cookedTranslator()(_entries.first().to));
}

void StagedParameters::_paramSetSuccess(int componentId, const QString &name)
{
    if (!_isCurrent(componentId, name)) {
        return;
    }
    _guard.stop();
    _writtenNeedsReboot |= _entries.first().fact->vehicleRebootRequired();
    ++_written;
    _remove(0);
    _writeNext();
}

void StagedParameters::_paramSetFailure(int componentId, const QString &name)
{
    if (_isCurrent(componentId, name)) {
        _stop(tr("The vehicle did not confirm %1").arg(name), tr("Not confirmed"));
    }
}

void StagedParameters::_writeTimeout()
{
    if (_writing) {
        const QString name = !_entries.isEmpty() && _entries.first().fact ? _entries.first().fact->name() : QString();
        _stop(tr("The vehicle did not confirm %1").arg(name), tr("Not confirmed"));
    }
}

void StagedParameters::_stop(const QString &message, const QString &entryError)
{
    _guard.stop();
    if (!_entries.isEmpty()) {
        _entries.first().error = entryError;
    }
    _writing = false;
    _failed = true;
    _message = _written > 0 ? message + QStringLiteral(". ") + tr("Written before that: %1").arg(_written) : message;
    _notify();
}

/// After an unconfirmed write the Fact holds a value that the vehicle may not have: ask the vehicle.
void StagedParameters::_readBack(const Entry &entry) const
{
    if (!entry.error.isEmpty() && entry.fact && _vehicle) {
        _vehicle->parameterManager()->refreshParameter(entry.fact->componentId(), entry.fact->name());
    }
}

/// The vehicle reported the parameter while a change was waiting: another page wrote it, it was read
/// back after a failed write, or the confirmation of that write came late.
void StagedParameters::_vehicleValueChanged(Fact *fact)
{
    const qsizetype index = _indexOf(fact);
    if (index < 0 || (_writing && index == 0)) {
        return;
    }
    _entries[index].from = fact->cookedValue();
    if (_same(_entries.at(index).from, _entries.at(index).to)) {
        if (!_entries.at(index).error.isEmpty()) {
            _failed = false;
            _message.clear();
        }
        _remove(index);
    }
    _notify();
}

qsizetype StagedParameters::_indexOf(const Fact *fact) const
{
    for (qsizetype i = 0; i < _entries.count(); ++i) {
        if (fact && _entries.at(i).fact == fact) {
            return i;
        }
    }
    return -1;
}

void StagedParameters::_remove(qsizetype index)
{
    disconnect(_entries.at(index).connection);
    _entries.removeAt(index);
}

bool StagedParameters::_isCurrent(int componentId, const QString &name) const
{
    return _writing && !_entries.isEmpty() && _entries.first().fact
        && _entries.first().fact->componentId() == componentId && _entries.first().fact->name() == name;
}

void StagedParameters::_notify()
{
    ++_revision;
    emit changed();
}

bool StagedParameters::_same(const QVariant &a, const QVariant &b)
{
    bool aOk = false;
    bool bOk = false;
    const double x = a.toDouble(&aOk);
    const double y = b.toDouble(&bOk);
    if (aOk && bOk) {
        return std::abs(x - y) <= 1e-5 * std::max(1.0, std::max(std::abs(x), std::abs(y)));
    }
    return a.toString() == b.toString();
}

QString StagedParameters::_text(const Fact *fact, const QVariant &cookedValue)
{
    const QVariantList values = fact->enumValues();
    const QStringList strings = fact->enumStrings();
    for (qsizetype i = 0; i < values.count() && i < strings.count(); ++i) {
        if (_same(values.at(i), cookedValue)) {
            return strings.at(i);
        }
    }
    bool ok = false;
    const double number = cookedValue.toDouble(&ok);
    QString text = ok ? QString::number(number, 'f', fact->decimalPlaces()) : cookedValue.toString();
    if (ok && text.contains(QLatin1Char('.'))) {
        while (text.endsWith(QLatin1Char('0'))) {
            text.chop(1);
        }
        if (text.endsWith(QLatin1Char('.'))) {
            text.chop(1);
        }
    }
    const QString units = fact->cookedUnits();
    return units.isEmpty() ? text : text + QLatin1Char(' ') + units;
}
