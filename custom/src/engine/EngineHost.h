#pragma once

#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QTimer>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>

struct EngineParts;

/// Runs the engine of DroneHub on a thread of its own, from the start of the app to its end.
///
/// Off unless it was switched on before the app started; it never changes while the app runs, so no vehicle in flight goes
/// from one way of talking to the other. After an error it stays off and says so (Failed): whoever uses it must show that,
/// and must not go back to the old way by itself.
///
/// It has the links that EngineLinks gives it. Its heartbeat says that the pilot is there: it ends 3 s after the thread of
/// this object, the one of the screen, has given its last sign, and it does not begin when the user has switched the heartbeat off.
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

    /// Once. False: it has run already. systemId: of this ground station, for good. marks: the folder where it writes down which
    /// uploads have begun, for one app at a time: a second one uploads nothing and says so. Empty: only in the memory, for tests
    bool start(uint8_t systemId = 255, const QString &marks = QString());
    /// Waits for the thread. What was posted before is done, what comes later is not
    void stop();

    State state() const { return _state; }
    /// Why it is Failed. For the log and for the pilot
    QString error() const;

    /// Does it on the thread of the engine, in this order, and never waits. False: it is not running. An exception from it is
    /// an error of the engine
    bool post(std::function<void(EngineParts &)> work);

    /// For what the vehicle does at once: an order that the engine comes to only later than kOrderGoodFor is not given any more, and
    /// `late` is called in its place, on the thread of the engine. An engine that hangs and goes on after a minute would arm a vehicle
    /// that somebody is standing at by now. False: it does not run, or does not answer
    bool postOrder(std::function<void(EngineParts &)> work, std::function<void()> late);
    /// As long as the vehicle hears the heartbeat of a pilot who is silent
    static constexpr std::chrono::milliseconds kOrderGoodFor{3000};

    /// False: it runs, and has said nothing for 4 s. It hangs, or the computer is too slow for it. Its heartbeat has ended by then, too
    bool answers() const { return _answers; }

signals:
    /// Always on the thread of this object
    void stateChanged();
    void answersChanged();

private:
    struct Thread;

    void _run(uint8_t systemId, const QString &marks);
    void _pilotIsThere();
    void _ask();
    void _setAnswers(bool answers);
    void _failed(const char *what);

    std::unique_ptr<Thread> _thread;
    std::atomic<State> _state = State::Off;
    QTimer _sign;                       ///< of the pilot's side
    QTimer _question;
    int _unanswered = 0;                ///< questions since the last answer
    bool _asked = false;                ///< one is on its way
    bool _answers = true;
};
