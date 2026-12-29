#pragma once

#include <QtCore/QObject>
#include <QtCore/QString>

#include <atomic>
#include <functional>
#include <memory>

struct EngineParts;

/// Runs the engine of DroneHub on a thread of its own, from the start of the app to its end.
///
/// Off unless it was switched on before the app started; it never changes while the app runs, so no vehicle in flight goes
/// from one way of talking to the other. After an error it stays off and says so (Failed): whoever uses it must show that,
/// and must not go back to the old way by itself.
///
/// It has no link yet, so it sends nothing, not even a heartbeat.
class EngineHost : public QObject
{
    Q_OBJECT

public:
    enum class State { Off, Running, Stopped, Failed };
    Q_ENUM(State)

    explicit EngineHost(QObject *parent = nullptr);
    ~EngineHost() override;             ///< Stops it

    /// QSettings, bool; no entry: off
    static constexpr const char *kSetting = "DroneHub/engine";
    static bool switchedOn();

    /// Once. False: it has run already
    bool start();
    /// Waits for the thread. What was posted before is done, what comes later is not
    void stop();

    State state() const { return _state; }
    /// Why it is Failed. For the log and for the pilot
    QString error() const;

    /// Does it on the thread of the engine, in this order, and never waits. False: it is not running. An exception from it is
    /// an error of the engine
    bool post(std::function<void(EngineParts &)> work);

signals:
    /// Always on the thread of this object
    void stateChanged();

private:
    struct Thread;

    void _run();
    void _failed(const char *what);

    std::unique_ptr<Thread> _thread;
    std::atomic<State> _state = State::Off;
};
