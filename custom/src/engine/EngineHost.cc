#include <asio/post.hpp>
#include <asio/steady_timer.hpp>

#include "EngineParts.h"

#include "EngineHost.h"
#include "QGCLoggingCategory.h"

#include <QtCore/QMetaObject>
#include <QtCore/QSettings>

#include <chrono>
#include <exception>
#include <mutex>
#include <thread>

QGC_LOGGING_CATEGORY(EngineHostLog, "DroneHub.EngineHost")

namespace {

constexpr auto kTick = std::chrono::milliseconds(50);       // as dh-engine, the program that the engine is tested with

void tick(asio::steady_timer &timer, EngineParts &parts)
{
    parts.engine.tick();
    parts.params.tick();
    parts.roundTrip.tick();
    parts.missions.tick();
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
}

EngineHost::~EngineHost()
{
    stop();
}

bool EngineHost::switchedOn()
{
    return QSettings().value(QLatin1StringView(kSetting), false).toBool();
}

bool EngineHost::start()
{
    if (_state != State::Off) {
        return false;
    }
    _state = State::Running;
    _thread->thread = std::thread([this]() { _run(); });
    qCInfo(EngineHostLog) << "the engine runs";
    emit stateChanged();
    return true;
}

void EngineHost::stop()
{
    if (!_thread->thread.joinable()) {
        return;
    }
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

void EngineHost::_run()
{
    try {
        EngineParts parts(_thread->loop);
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
