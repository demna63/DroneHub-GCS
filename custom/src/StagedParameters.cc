#include "StagedParameters.h"

#include <QtCore/QRegularExpression>

#include <algorithm>
#include <cmath>

#include "Fact.h"
#include "FactMetaData.h"
#include "MultiVehicleManager.h"
#include "ParameterManager.h"
#include "ParameterTransfer.h"
#include "Vehicle.h"

namespace {
/// Gains of the attitude, rate, position and velocity controllers: what the PID tuning pages show, without
/// the limits and the modes that are on the same pages
bool isControllerGain(const QString &name)
{
    static const QRegularExpression gains(QStringLiteral(
        "^(?:ATC_(?:ANG|RAT)_(?:RLL|PIT|YAW)_[PID]"
        "|(?:MC|SC)_(?:ROLL|PITCH|YAW)(?:RATE_[KPID]|_P)"
        "|MPC_(?:XY|Z)_(?:P|VEL_[PID]_ACC)"
        "|SPC_(?:POS|VEL)_[PID]"
        "|FW_(?:[RPY]R_(?:P|I|D|FF)|[RP]_TC|RLL_TO_YAW_FF|T_HRATE_FF))$"));
    return gains.match(name).hasMatch();
}

QString flightKey(const Fact *fact)
{
    return QString::number(fact->componentId()) + QLatin1Char('/') + fact->name();
}
}

StagedParameters::StagedParameters(QObject *parent)
    : QObject(parent)
{
    _guard.setSingleShot(true);
    _guard.setInterval(kGuardMs);
    connect(&_guard, &QTimer::timeout, this, &StagedParameters::_writeTimeout);
    _settle.setSingleShot(true);
    _settle.setInterval(kSettleMs);
    connect(&_settle, &QTimer::timeout, this, &StagedParameters::_notify);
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
    _inFlight = false;
    _beforeFlight.clear();
    _switchedOff.clear();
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
                { QStringLiteral("suggested"), entry.suggested },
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
    // A Fact without a name is no parameter: the vehicle would never confirm it
    if (!fact || fact->name().isEmpty() || !_vehicle || _writing) {
        return tr("Not possible right now");
    }
    QString error = fact->validate(cookedValue.toString(), true /* convertOnly */);
    if (!error.isEmpty()) {
        return error;   // not a number
    }
    const qsizetype index = _indexOf(fact);
    const QVariant from = index >= 0 ? _entries.at(index).from : fact->cookedValue();
    // The way back to the value of the vehicle is always open, even when that one is outside the limits
    const bool same = _same(fact, from, cookedValue);
    if (!same) {
        error = fact->validate(cookedValue.toString(), false /* convertOnly */);
        if (!error.isEmpty()) {
            return error;
        }
    }

    _message.clear();
    _failed = false;
    if (same) {
        if (index >= 0) {
            _remove(index);
        }
    } else if (index >= 0) {
        _entries[index].to = cookedValue;
        _entries[index].error.clear();
        _entries[index].suggested = false;  // the user has decided on this one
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

int StagedParameters::suggestedCount() const
{
    return static_cast<int>(std::count_if(_entries.cbegin(), _entries.cend(), [](const Entry &entry) { return entry.suggested; }));
}

QString StagedParameters::suggest(Fact *fact, const QVariant &cookedValue)
{
    if (!fact || !_vehicle) {
        return QStringLiteral("no such parameter on this vehicle");
    }
    if (_writing) {
        return QStringLiteral("the app is writing parameters right now, try again in a few seconds");
    }
    if (fact->readOnly()) {
        return QStringLiteral("this parameter is read-only");
    }
    qsizetype index = _indexOf(fact);
    if (index >= 0 && !_entries.at(index).suggested) {
        return QStringLiteral("the user has already prepared a change of this parameter: %1").arg(_text(fact, _entries.at(index).to));
    }

    // Limits are checked by the Fact. A list of choices or flags is not, so do it here.
    bool isNumber = false;
    const double number = cookedValue.toDouble(&isNumber);
    if (!fact->typeIsString() && !isNumber) {
        return QStringLiteral("the value must be a number");
    }
    const QVariantList choices = fact->enumValues();
    if (!choices.isEmpty() && std::none_of(choices.cbegin(), choices.cend(), [&](const QVariant &choice) { return _same(fact, choice, cookedValue); })) {
        return QStringLiteral("not one of the options of this parameter");
    }
    const QVariantList flags = fact->bitmaskValues();
    if (!flags.isEmpty()) {
        quint64 known = 0;
        for (const QVariant &flag : flags) {
            known |= flag.toULongLong();
        }
        if (number < 0 || number != std::floor(number) || (static_cast<quint64>(number) & ~known) != 0) {
            return QStringLiteral("not a sum of the flags of this parameter");
        }
    }

    const QString error = set(fact, cookedValue);
    if (!error.isEmpty()) {
        return error;
    }
    index = _indexOf(fact);
    if (index < 0) {
        return QStringLiteral("the vehicle already has this value");
    }
    _entries[index].suggested = true;
    _settle.start();
    _notify();
    return QString();
}

void StagedParameters::setSuggestionReason(const QString &reason)
{
    _suggestionReason = reason;
    _notify();
}

QStringList StagedParameters::withdrawSuggestions(const QStringList &names)
{
    QStringList removed;
    if (_writing) {
        return removed;
    }
    for (qsizetype i = _entries.count() - 1; i >= 0; --i) {
        const Entry &entry = _entries.at(i);
        const QString name = entry.fact ? entry.fact->name() : QString();
        if (entry.suggested && (names.isEmpty() || names.contains(name))) {
            _readBack(entry);
            _remove(i);
            removed.prepend(name);
        }
    }
    if (!removed.isEmpty()) {
        _settle.start();
        _notify();
    }
    return removed;
}

QVariant StagedParameters::value(Fact *fact) const
{
    if (!fact) {
        return QVariant();
    }
    const qsizetype index = _indexOf(fact);
    return index >= 0 ? _entries.at(index).to : fact->cookedValue();
}

QVariant StagedParameters::vehicleValue(Fact *fact) const
{
    if (!fact) {
        return QVariant();
    }
    const qsizetype index = _indexOf(fact);
    return index >= 0 ? _entries.at(index).from : fact->cookedValue();
}

QVariant StagedParameters::rawValue(Fact *fact) const
{
    // The translator that QGC calls "cooked" turns a cooked value into a raw one
    return fact && fact->metaData() ? fact->metaData()->cookedTranslator()(value(fact)) : value(fact);
}

QVariant StagedParameters::vehicleRawValue(Fact *fact) const
{
    return fact->metaData() ? fact->metaData()->cookedTranslator()(vehicleValue(fact)) : vehicleValue(fact);
}

QVariant StagedParameters::ownRawValue(Fact *fact) const
{
    const qsizetype index = _indexOf(fact);
    if (index < 0 || !_entries.at(index).suggested) {
        return rawValue(fact);
    }
    return vehicleRawValue(fact);
}

QString StagedParameters::setRaw(Fact *fact, const QVariant &rawValue)
{
    return set(fact, fact && fact->metaData() ? fact->metaData()->rawTranslator()(rawValue) : rawValue);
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
    _start(false);
}

void StagedParameters::writeInFlight()
{
    if (flightObstacle().isEmpty()) {
        _start(true);
    }
}

QString StagedParameters::flightObstacle() const
{
    for (const Entry &entry : _entries) {
        const QString obstacle = _flightObstacle(entry);
        if (!obstacle.isEmpty()) {
            return obstacle;
        }
    }
    return QString();
}

QString StagedParameters::_flightObstacle(const Entry &entry) const
{
    const Fact *const fact = entry.fact;
    if (!fact) {
        return QString();   // gone with a parameter reload, skipped by _writeNext()
    }
    if (entry.suggested) {
        return tr("%1 is a suggestion of Claude: write it after the vehicle is disarmed").arg(fact->name());
    }
    if (!isControllerGain(fact->name()) || fact->type() != FactMetaData::valueTypeFloat || fact->vehicleRebootRequired()) {
        return tr("%1 is not a controller gain: write it after the vehicle is disarmed").arg(fact->name());
    }
    const auto before = _beforeFlight.constFind(flightKey(fact));
    if (before != _beforeFlight.cend() && _same(fact, *before, entry.to)) {
        return QString();
    }
    const double from = entry.from.toDouble();
    const double to = entry.to.toDouble();
    // A slipped digit must not reach a flying vehicle. From zero, or across it, every step is a large one.
    const double tolerance = 1e-6;
    const double ratio = from != 0 ? to / from : 0;
    if (ratio > kMaxFlightStep * (1 + tolerance) || ratio < (1 - tolerance) / kMaxFlightStep) {
        return tr("%1: too large a step for a flying vehicle, at most double or half at a time").arg(fact->name());
    }
    return QString();
}

void StagedParameters::_start(bool inFlight)
{
    if (!canWrite() || _entries.isEmpty() || !_vehicle) {
        return;
    }
    if (ParameterTransfer::instance() && _vehicle->parameterManager()->pendingWrites()) {
        // The engine writes one after the other. Behind a file these changes would wait in its queue, and the 15 s for the
        // answer of the vehicle would run out before anything was sent: "not confirmed", and written all the same later
        _message = tr("Other parameters are still being written. Write these when that has ended");
        _notify();
        return;
    }
    _inFlight = inFlight;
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
    _newBeforeFlight.clear();
    if (_vehicle->armed()) {
        // Checked again for every change: the vehicle can be armed in the middle of the list
        const QString obstacle = _inFlight ? _flightObstacle(_entries.first()) : tr("Not written: the vehicle is armed");
        if (!obstacle.isEmpty()) {
            _stop(obstacle);
            return;
        }
        const QString key = flightKey(_entries.first().fact);
        if (!_beforeFlight.contains(key)) {
            _beforeFlight.insert(key, _entries.first().from);
            _newBeforeFlight = key;
        }
    }

    _notify();
    _guard.start();
    // With the engine it is also checked between its attempts. Without it this says nothing
    const ParameterTransfer::OnlyDisarmed onlyDisarmed(!_inFlight);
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
    if (!_isCurrent(componentId, name)) {
        return;
    }
    const QString why = _vehicle ? _vehicle->parameterManager()->writeError() : QString();
    if (why.isEmpty()) {
        _stop(tr("The vehicle did not confirm %1").arg(name), tr("Not confirmed"));
        return;
    }
    // Written by the engine: the Fact has again what the vehicle has, perhaps another value than the one that was shown
    Fact *const fact = _entries.first().fact;
    if (!_newBeforeFlight.isEmpty() && !_same(fact, _entries.first().from, fact->cookedValue())) {
        (void) _beforeFlight.remove(_newBeforeFlight);      // it never had the value that was taken for the one from before
    }
    _stop(tr("The vehicle did not confirm %1").arg(name) + QStringLiteral(". ") + why, why);
    _vehicleValueChanged(fact);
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
    QStringList text(message);
    if (_written > 0) {
        text.append(tr("Written before that: %1").arg(_written));
    }
    // The first one was sent when it has an error of its own
    const qsizetype notSent = _entries.count() - (entryError.isEmpty() || _entries.isEmpty() ? 0 : 1);
    if (notSent > 0) {
        text.append(tr("Not sent: %1").arg(notSent));
    }
    _message = text.join(QStringLiteral(". "));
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
    if (_same(fact, _entries.at(index).from, _entries.at(index).to)) {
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

namespace {
/// The value as the Fact would hold it: converted to the units and the type of the vehicle
QVariant typedRaw(const Fact *fact, const QVariant &cookedValue)
{
    QVariant typed;
    QString error;
    const FactMetaData *const metaData = const_cast<Fact*>(fact)->metaData();
    return metaData && metaData->convertAndValidateRaw(metaData->cookedTranslator()(cookedValue), true /* convertOnly */, typed, error) ? typed : QVariant();
}
}

bool StagedParameters::_same(const Fact *fact, const QVariant &a, const QVariant &b)
{
    const QVariant x = typedRaw(fact, a);
    const QVariant y = typedRaw(fact, b);
    if (!x.isValid() || !y.isValid()) {
        return a.toString() == b.toString();
    }
    if (fact->type() == FactMetaData::valueTypeFloat || fact->type() == FactMetaData::valueTypeDouble) {
        // Unit conversions and the text in a field cost the last bit or two of a float, never more
        const double difference = std::abs(x.toDouble() - y.toDouble());
        return difference <= 3e-7 * std::max(std::abs(x.toDouble()), std::abs(y.toDouble()));
    }
    return x == y;
}

QString StagedParameters::numberText(const Fact *fact, const QVariant &cookedValue)
{
    bool ok = false;
    const double number = cookedValue.toDouble(&ok);
    if (!fact || fact->typeIsString() || !ok || !std::isfinite(number)) {
        return cookedValue.toString();
    }
    if (number == 0) {
        return QStringLiteral("0");
    }
    // The fewest digits that still give the same number: a float holds about 7, a double 15, an integer all
    const bool isFloat = fact->type() == FactMetaData::valueTypeFloat;
    const double tolerance = std::abs(number) * (isFloat ? 1.2e-7 : 1e-15);
    int digits = 1;
    while (digits < (isFloat ? 9 : 17) && std::abs(QString::number(number, 'g', digits).toDouble() - number) > tolerance) {
        ++digits;
    }
    // Never with an exponent
    const int exponent = static_cast<int>(std::floor(std::log10(std::abs(QString::number(number, 'g', digits).toDouble()))));
    return QString::number(number, 'f', std::max(0, digits - 1 - exponent));
}

QString StagedParameters::_text(const Fact *fact, const QVariant &cookedValue)
{
    const QVariantList values = fact->enumValues();
    const QStringList strings = fact->enumStrings();
    for (qsizetype i = 0; i < values.count() && i < strings.count(); ++i) {
        if (_same(fact, values.at(i), cookedValue)) {
            return strings.at(i);
        }
    }
    const QString text = numberText(fact, cookedValue);
    const QString units = fact->cookedUnits();
    return units.isEmpty() ? text : text + QLatin1Char(' ') + units;
}
