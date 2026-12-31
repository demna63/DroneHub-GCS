#pragma once

#include <QtCore/QObject>
#include <QtCore/QString>

#include <memory>

#include "ParameterTransfer.h"

class EngineHost;

/// The parameters of the vehicles, read by the engine (dh::Params) and given to the ParameterManagers of the app. While it exists they send nothing
/// themselves. When the engine has failed or stopped, what is on the screen is said to be old, every request ends with an error, and nobody
/// goes back to the old way.
///
/// The engine is only reached through EngineHost::post(), and what it says comes back to the main thread through a queue.
///
/// A write is one change of dh::Params::write(): sent only when the list is right, and confirmed by the answer of the vehicle. When the list may
/// be old and the vehicle flies, the engine first reads this one parameter, and writes only when the vehicle has what the user has seen.
class EngineParams : public QObject, public ParameterTransfer
{
    Q_OBJECT

public:
    /// The host has to run already. From now on this is ParameterTransfer::instance(). `storeFolder`: where the lists of PX4 are kept
    EngineParams(EngineHost *host, const QString &storeFolder, QObject *parent = nullptr);
    ~EngineParams() override;

    void watch(int vehicleId, QObject *receiver, std::function<void(const News &)> news) override;
    void load(int vehicleId, From from) override;
    void read(int vehicleId, const QString &name, QObject *receiver, std::function<void(const std::optional<Value> &value, const QString &why)> reply) override;
    void write(int vehicleId, const QString &name, const Value &value, When when, QObject *receiver,
               std::function<void(const std::optional<Value> &now, const QString &why)> reply) override;

    /// For the user. `reason`: dh::Params::Reason. Empty when there is no text for it
    static QString causeText(int reason);

private:
    struct Private;
    struct Mailbox;

    void _begun(int vehicleId, News news);
    void _give(int vehicleId, News news);
    void _changed(int vehicleId, const QString &name, const Value &value);
    void _endRead(int number, const std::optional<Value> &value, const QString &why);
    void _endWrite(int number, const std::optional<Value> &now, const QString &why);
    void _endAll(const QString &why);
    void _askProgress();
    void _hostChanged();
    QString _whyNotRunning() const;

    std::unique_ptr<Private> _d;
};
