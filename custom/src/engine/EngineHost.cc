#include <asio/post.hpp>
#include <asio/steady_timer.hpp>

#include "EngineParts.h"
#include "MarkFiles.h"

#include "EngineHost.h"
#include "Fact.h"
#include "MavlinkSettings.h"
#include "QGCLoggingCategory.h"
#include "SettingsManager.h"

#include <QtCore/QMetaObject>
#include <QtCore/QSettings>

#include <chrono>
#include <exception>
#include <mutex>
#include <thread>

QGC_LOGGING_CATEGORY(EngineHostLog, "DroneHub.EngineHost")

namespace {

constexpr auto kPilotSilentAfter = std::chrono::seconds(3);
constexpr auto kSignEvery = std::chrono::seconds(1);
/// Well within the time after which VehicleLinkManager calls a link lost of which it hears nothing
constexpr auto kAskEvery = std::chrono::milliseconds(500);
/// So many questions without an answer are 4 s: longer than QGC waits for a heartbeat before it calls the vehicle lost, so the two do not
/// say opposite things for a moment. Questions are counted, not time: when the app itself stands still, the answers wait in its queue, and
/// the clock would blame the engine for it. A standstill is one question, however long it was
constexpr int kSilentAsks = 8;
constexpr auto kTick = std::chrono::milliseconds(50);       // as dh-engine, the program that the engine is tested with

void tick(asio::steady_timer &timer, EngineParts &parts)
{
    parts.engine.tick();
    parts.params.tick();
    parts.roundTrip.tick();
    parts.missions.tick();
    parts.commands.tick();
    timer.expires_after(kTick);
    timer.async_wait([&timer, &parts](const asio::error_code &error) {
        if (!error) {
            tick(timer, parts);
        }
    });
}

}  // namespace

struct EngineHost::Thread
{
    asio::io_context loop;
    EngineParts *parts = nullptr;       ///< only on the thread
    std::thread thread;
    mutable std::mutex mutex;
    QString error;
};

EngineHost::EngineHost(QObject *parent)
    : QObject(parent)
    , _thread(std::make_unique<Thread>())
{
    _sign.setInterval(kSignEvery);
    (void) connect(&_sign, &QTimer::timeout, this, &EngineHost::_pilotIsThere);
    _question.setInterval(kAskEvery);
    (void) connect(&_question, &QTimer::timeout, this, &EngineHost::_ask);
}

EngineHost::~EngineHost()
{
    stop();
}

bool EngineHost::switchedOn()
{
    return QSettings().value(QLatin1StringView(kSetting), false).toBool();
}

bool EngineHost::start(uint8_t systemId, const QString &marks)
{
    if (_state != State::Off) {
        return false;
    }
    _state = State::Running;
    _thread->thread = std::thread([this, systemId, marks]() { _run(systemId, marks); });
    _pilotIsThere();
    _sign.start();
    _question.start();
    qCInfo(EngineHostLog) << "the engine runs";
    emit stateChanged();
    return true;
}

void EngineHost::stop()
{
    if (!_thread->thread.joinable()) {
        return;
    }
    _sign.stop();
    _question.stop();
    asio::post(_thread->loop, [this]() { _thread->loop.stop(); });
    _thread->thread.join();
    State running = State::Running;
    if (_state.compare_exchange_strong(running, State::Stopped)) {
        qCInfo(EngineHostLog) << "the engine has stopped";
        emit stateChanged();
    }
}

QString EngineHost::error() const
{
    const std::lock_guard lock(_thread->mutex);
    return _thread->error;
}

bool EngineHost::post(std::function<void(EngineParts &)> work)
{
    if (_state != State::Running) {
        return false;
    }
    asio::post(_thread->loop, [this, work = std::move(work)]() { work(*_thread->parts); });
    return true;
}

bool EngineHost::postOrder(std::function<void(EngineParts &)> work, std::function<void()> late)
{
    if (!_answers) {
        return false;
    }
    return post([work = std::move(work), late = std::move(late), given = std::chrono::steady_clock::now()](EngineParts &parts) {
        if (std::chrono::steady_clock::now() - given > kOrderGoodFor) {
            qCWarning(EngineHostLog) << "an order came too late and was not given";
            late();
        } else {
            work(parts);
        }
    });
}

void EngineHost::_ask()
{
    if (_state != State::Running) {
        _question.stop();               // what it is then says state()
        _setAnswers(true);
        return;
    }
    if (_unanswered >= kSilentAsks) {
        _setAnswers(false);
    } else {
        ++_unanswered;
    }
    if (_asked) {
        return;
    }
    _asked = post([this](EngineParts &) {
        (void) QMetaObject::invokeMethod(this, [this]() {
            _asked = false;
            _unanswered = 0;
            _setAnswers(true);
        }, Qt::QueuedConnection);
    });
}

void EngineHost::_setAnswers(bool answers)
{
    if (_answers == answers) {
        return;
    }
    _answers = answers;
    if (answers) {
        qCInfo(EngineHostLog) << "the engine answers again";
    } else {
        qCWarning(EngineHostLog) << "the engine runs and does not answer";
    }
    emit answersChanged();
}

/// From the thread of the screen, and that is the point: when it hangs, nobody is flying, and the vehicle has to notice it
void EngineHost::_pilotIsThere()
{
    if (SettingsManager::instance()->mavlinkSettings()->sendGCSHeartbeat()->rawValue().toBool()) {
        (void) post([](EngineParts &parts) { parts.engine.pilotIsThere(); });
    }
}

void EngineHost::_run(uint8_t systemId, const QString &marks)
{
    try {
        dh::Engine::Config config;
        config.systemId = systemId;
        config.askOnlyWay = true;
        config.pilotSilentAfter = kPilotSilentAfter;
        EngineParts parts(_thread->loop, config, marks.isEmpty() ? nullptr : std::make_unique<dh::MarkFiles>(marks.toStdU16String()));
        asio::steady_timer timer(_thread->loop);
        _thread->parts = &parts;
        tick(timer, parts);
        _thread->loop.run();
    } catch (const std::exception &error) {
        _failed(error.what());
    } catch (...) {
        _failed("unknown error");
    }
}

/// On the thread of the engine, whose parts are gone by now, and the links with them
void EngineHost::_failed(const char *what)
{
    {
        const std::lock_guard lock(_thread->mutex);
        _thread->error = QString::fromUtf8(what);
    }
    _state = State::Failed;
    qCCritical(EngineHostLog) << "the engine has failed and stays off:" << what;
    (void) QMetaObject::invokeMethod(this, &EngineHost::stateChanged, Qt::QueuedConnection);
}
