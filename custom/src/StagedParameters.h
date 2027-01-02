#pragma once

#include <QtCore/QHash>
#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QStringList>
#include <QtCore/QTimer>
#include <QtCore/QVariantList>
#include <QtCore/QVariantMap>

class Fact;
class Vehicle;

/// Parameter changes that wait on the ground until the user writes them to the vehicle.
///
/// The QML pages stage values with set(); write() then sends them one at a time and waits for the
/// vehicle to confirm each one (ParameterManager retries PARAM_SET and reports the outcome). The first
/// failure stops the run: that change and the ones after it stay staged. Changes belong to the active
/// vehicle and are dropped when it changes.
///
/// Nothing is written while the vehicle is armed, with one exception: the PID tuning pages, whose gains are
/// tried in the air, may call writeInFlight(). It takes only controller gains, only the user's own changes,
/// and no more than double or half of the present value (flightObstacle()).
///
/// Claude can add changes too (suggest()). They are marked, carry a reason, never replace a change that
/// the user staged, and keep write() closed for a moment so that nobody confirms a list that has just
/// changed under the pointer.
///
/// Main thread only, like the Facts it works on.
class StagedParameters : public QObject
{
    Q_OBJECT
    /// Bumped on every change; read it in a QML binding next to value() to keep the binding live
    Q_PROPERTY(int revision READ revision NOTIFY changed)
    Q_PROPERTY(int count READ count NOTIFY changed)
    /// [{ name, label, from, to, error, suggested }] in the order they will be written
    Q_PROPERTY(QVariantList changes READ changes NOTIFY changed)
    Q_PROPERTY(bool writing READ writing NOTIFY changed)
    /// A staged or just written parameter needs a restart of the autopilot
    Q_PROPERTY(bool rebootRequired READ rebootRequired NOTIFY changed)
    /// Result of the last write(), translated; empty when there is nothing to report
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(bool failed READ failed NOTIFY changed)
    /// Changes that Claude suggested
    Q_PROPERTY(int suggestedCount READ suggestedCount NOTIFY changed)
    /// Claude's reason for them, plain text
    Q_PROPERTY(QString suggestionReason READ suggestionReason NOTIFY changed)
    /// False while writing and right after a suggestion arrived
    Q_PROPERTY(bool canWrite READ canWrite NOTIFY changed)
    /// Why the list cannot be written while the vehicle is armed, translated; empty when it can (writeInFlight)
    Q_PROPERTY(QString flightObstacle READ flightObstacle NOTIFY changed)

public:
    explicit StagedParameters(QObject *parent = nullptr);

    /// Connects to the vehicle list. Call once, after QGC has created it.
    void init();

    int revision() const { return _revision; }
    int count() const { return static_cast<int>(_entries.count()); }
    QVariantList changes() const;
    bool writing() const { return _writing; }
    bool rebootRequired() const;
    QString message() const { return _message; }
    bool failed() const { return _failed; }
    int suggestedCount() const;
    QString suggestionReason() const { return suggestedCount() > 0 ? _suggestionReason : QString(); }
    bool canWrite() const { return !_writing && !_settle.isActive(); }
    QString flightObstacle() const;

    /// Stages a value on Claude's behalf. Returns why it was refused (English, for Claude), empty when accepted.
    QString suggest(Fact *fact, const QVariant &cookedValue);
    void setSuggestionReason(const QString &reason);
    /// Takes back what Claude suggested and the user has not written; empty list = all of it. Returns the names.
    QStringList withdrawSuggestions(const QStringList &names);

    /// Stages a value in the units the user sees. Staging the vehicle's own value drops the change.
    /// Returns the validation error, empty when the value was accepted.
    Q_INVOKABLE QString set(Fact *fact, const QVariant &cookedValue);
    /// The staged value, or the vehicle's when nothing is staged
    Q_INVOKABLE QVariant value(Fact *fact) const;
    /// What the vehicle has, as far as it has confirmed. Not the same as Fact::value while a change is staged: a write
    /// puts the new value into the Fact before the vehicle answers, and it can stay there when no answer comes
    Q_INVOKABLE QVariant vehicleValue(Fact *fact) const;
    Q_INVOKABLE QVariant vehicleRawValue(Fact *fact) const;
    /// The same two in the units of the vehicle, for conditions and values that a page definition writes in them
    Q_INVOKABLE QVariant rawValue(Fact *fact) const;
    Q_INVOKABLE QString setRaw(Fact *fact, const QVariant &rawValue);
    /// As rawValue(), but not what Claude suggests: then the value of the vehicle. What the user himself has chosen
    Q_INVOKABLE QVariant ownRawValue(Fact *fact) const;
    Q_INVOKABLE bool contains(Fact *fact) const;
    /// A cooked value with all the digits that the parameter holds. Fact::cookedValueString rounds to the
    /// decimal places of the metadata, which hide a part of many values (0.0036 is shown as 0.004).
    Q_INVOKABLE static QString numberText(const Fact *fact, const QVariant &cookedValue);
    Q_INVOKABLE void discard(Fact *fact);
    Q_INVOKABLE void discardAll();
    Q_INVOKABLE void write();
    /// Writes also while the vehicle is armed. Does nothing when there is a flightObstacle().
    Q_INVOKABLE void writeInFlight();

    /// What a switch of a setup page took away when it was switched off: {parameter: raw value}. Switched on again it gives that back,
    /// so that a return does not become a landing (StagedFacts.qml). Until another vehicle is the active one
    Q_INVOKABLE void rememberSwitchedOff(const QString &switchName, const QVariantMap &rawValues) { _switchedOff.insert(switchName, rawValues); }
    Q_INVOKABLE QVariantMap switchedOff(const QString &switchName) const { return _switchedOff.value(switchName); }

signals:
    void changed();

private slots:
    void _activeVehicleChanged(Vehicle *vehicle);
    void _paramSetSuccess(int componentId, const QString &name);
    void _paramSetFailure(int componentId, const QString &name);
    void _writeTimeout();

private:
    struct Entry {
        QPointer<Fact>          fact;
        QVariant                from;       ///< vehicle's value (cooked)
        QVariant                to;         ///< staged value (cooked)
        QString                 error;
        bool                    suggested = false;
        QMetaObject::Connection connection;
    };

    qsizetype _indexOf(const Fact *fact) const;
    void _remove(qsizetype index);
    void _vehicleValueChanged(Fact *fact);
    void _readBack(const Entry &entry) const;
    void _start(bool inFlight);
    void _writeNext();
    /// Empty when this change may be written in flight
    QString _flightObstacle(const Entry &entry) const;
    void _stop(const QString &message, const QString &entryError = QString());
    void _notify();
    bool _isCurrent(int componentId, const QString &name) const;
    /// Both cooked. True when they are the same value for the vehicle: equal integers, floats equal to the last digits
    static bool _same(const Fact *fact, const QVariant &a, const QVariant &b);
    static QString _text(const Fact *fact, const QVariant &cookedValue);

    QPointer<Vehicle>   _vehicle;
    QList<Entry>        _entries;
    QTimer              _guard;             ///< Backstop: ParameterManager always answers, unless its link is gone
    QTimer              _settle;            ///< Runs right after a suggestion
    QString             _message;
    QString             _suggestionReason;
    int                 _revision = 0;
    int                 _written = 0;
    bool                _writing = false;
    bool                _inFlight = false;  ///< This run was started with writeInFlight()
    /// Values (cooked) from before the first change in flight, by component and name: the way back is always open
    QHash<QString, QVariant> _beforeFlight;
    QString             _newBeforeFlight;   ///< Its key that came with the change that is being written; empty when it was there
    QHash<QString, QVariantMap> _switchedOff;
    bool                _failed = false;
    bool                _writtenNeedsReboot = false;

    static constexpr int kGuardMs = 15000;
    static constexpr int kSettleMs = 1500;
    static constexpr double kMaxFlightStep = 2.0;
};
