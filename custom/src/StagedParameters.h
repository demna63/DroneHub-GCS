#pragma once

#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtCore/QVariantList>

class Fact;
class Vehicle;

/// Parameter changes that wait on the ground until the user writes them to the vehicle.
///
/// The QML pages stage values with set(); write() then sends them one at a time and waits for the
/// vehicle to confirm each one (ParameterManager retries PARAM_SET and reports the outcome). The first
/// failure stops the run: that change and the ones after it stay staged. Nothing is written while the
/// vehicle is armed. Changes belong to the active vehicle and are dropped when it changes.
///
/// Main thread only, like the Facts it works on.
class StagedParameters : public QObject
{
    Q_OBJECT
    /// Bumped on every change; read it in a QML binding next to value() to keep the binding live
    Q_PROPERTY(int revision READ revision NOTIFY changed)
    Q_PROPERTY(int count READ count NOTIFY changed)
    /// [{ name, label, from, to, error }] in the order they will be written
    Q_PROPERTY(QVariantList changes READ changes NOTIFY changed)
    Q_PROPERTY(bool writing READ writing NOTIFY changed)
    /// A staged or just written parameter needs a restart of the autopilot
    Q_PROPERTY(bool rebootRequired READ rebootRequired NOTIFY changed)
    /// Result of the last write(), translated; empty when there is nothing to report
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(bool failed READ failed NOTIFY changed)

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

    /// Stages a value in the units the user sees. Staging the vehicle's own value drops the change.
    /// Returns the validation error, empty when the value was accepted.
    Q_INVOKABLE QString set(Fact *fact, const QVariant &cookedValue);
    /// The staged value, or the vehicle's when nothing is staged
    Q_INVOKABLE QVariant value(Fact *fact) const;
    Q_INVOKABLE bool contains(Fact *fact) const;
    Q_INVOKABLE void discard(Fact *fact);
    Q_INVOKABLE void discardAll();
    Q_INVOKABLE void write();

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
        QMetaObject::Connection connection;
    };

    qsizetype _indexOf(const Fact *fact) const;
    void _remove(qsizetype index);
    void _vehicleValueChanged(Fact *fact);
    void _readBack(const Entry &entry) const;
    void _writeNext();
    void _stop(const QString &message, const QString &entryError = QString());
    void _notify();
    bool _isCurrent(int componentId, const QString &name) const;
    static bool _same(const QVariant &a, const QVariant &b);
    static QString _text(const Fact *fact, const QVariant &cookedValue);

    QPointer<Vehicle>   _vehicle;
    QList<Entry>        _entries;
    QTimer              _guard;             ///< Backstop: ParameterManager always answers, unless its link is gone
    QString             _message;
    int                 _revision = 0;
    int                 _written = 0;
    bool                _writing = false;
    bool                _failed = false;
    bool                _writtenNeedsReboot = false;

    static constexpr int kGuardMs = 15000;
};
