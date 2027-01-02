#include "MAVLinkLib.h"

#include "EngineParts.h"

#include "EngineHost.h"
#include "EngineParamValue.h"
#include "EngineParams.h"
#include "QGCLoggingCategory.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QMetaObject>
#include <QtCore/QPointer>
#include <QtCore/QSaveFile>
#include <QtCore/QTimer>

#include <map>
#include <mutex>
#include <optional>
#include <utility>

QGC_LOGGING_CATEGORY(EngineParamsLog, "DroneHub.EngineParams")

namespace {

using Reason = dh::Params::Reason;
using News = ParameterTransfer::News;

constexpr int kProgressMsecs = 250;

ParameterTransfer::State stateOf(dh::Params::State state)
{
    switch (state) {
    case dh::Params::State::Loading:
        return ParameterTransfer::State::Loading;
    case dh::Params::State::Complete:
        return ParameterTransfer::State::Complete;
    case dh::Params::State::Outdated:
        return ParameterTransfer::State::Outdated;
    case dh::Params::State::None:
    case dh::Params::State::Incomplete:
        break;
    }
    return ParameterTransfer::State::Incomplete;
}

QString textOf(const dh::Params::Why &why)
{
    const QString text = EngineParams::causeText(int(why.reason));
    return text.isEmpty() ? QString::fromStdString(why) : text;
}

/// Empty: the vehicle has confirmed the value. Never empty otherwise
QString textOf(const dh::Params::Written &written)
{
    using How = dh::Params::Written::How;
    const QString why = textOf(written.why);
    switch (written.how) {
    case How::Written:
        return {};
    case How::OldValue:
        return EngineParams::tr("The vehicle has kept the old value");
    case How::OtherValue:
        return EngineParams::tr("The vehicle has set another value");
    case How::Refused:
        return EngineParams::tr("The vehicle has refused it: %1").arg(why);
    case How::Unknown:
        return EngineParams::tr("%1. It may have the old value or the new one").arg(why);
    case How::NotSent:
        break;
    }
    return EngineParams::tr("%1. Nothing was sent").arg(why);
}

/// On the thread of the engine. `state` and `why` as they were said: at the end of the same tick they may be others already
News newsOf(const dh::Params &params, uint8_t systemId, dh::Params::State state, const dh::Params::Why &why)
{
    const dh::Params::Status status = params.status(systemId);
    News news;
    news.state = stateOf(state);
    news.whole = status.whole;
    news.known = int(status.known);
    news.count = status.count;
    if (news.state == ParameterTransfer::State::Incomplete || news.state == ParameterTransfer::State::Outdated) {
        news.why = textOf(why);
    }
    if (news.state != ParameterTransfer::State::Loading) {
        news.list.emplace();
        for (const auto &[name, param] : params.list(systemId)) {
            if (const auto value = paramForApp(param.type, param.value)) {
                news.list->insert(QString::fromStdString(name), *value);
            }
        }
    }
    return news;
}

}  // namespace

/// The way from the thread of the engine to the main one. It outlives EngineParams when the engine does
struct EngineParams::Mailbox
{
    std::mutex mutex;
    EngineParams *owner = nullptr;

    void post(std::function<void(EngineParams &)> work)
    {
        const std::lock_guard lock(mutex);
        if (owner) {
            (void) QMetaObject::invokeMethod(owner, [to = owner, work = std::move(work)]() { work(*to); }, Qt::QueuedConnection);
        }
    }
};

struct EngineParams::Private
{
    struct Watch
    {
        QPointer<QObject> receiver;
        std::function<void(const News &)> news;
        int asked = 0;                      ///< load() that the engine has not begun yet: what comes before that is about the time before
        bool on = false;                    ///< it has asked once
        State state = State::Loading;
        bool whole = false;
        QString why;
        List list;                          ///< what the vehicle has, as far as the app has heard
    };
    struct Read
    {
        int vehicleId = 0;
        QString name;
        QPointer<QObject> receiver;
        std::function<void(const std::optional<Value> &, const QString &)> reply;
    };

    struct Write
    {
        int vehicleId = 0;
        QString name;
        Value value;
        QPointer<QObject> receiver;
        std::function<void(const std::optional<Value> &, const QString &)> reply;
    };

    QPointer<EngineHost> host;
    std::shared_ptr<Mailbox> mailbox = std::make_shared<Mailbox>();
    std::map<int, Watch> watches;
    std::map<int, Read> reads;
    std::map<int, Write> writes;            ///< without an answer yet, in the order they were asked for
    int lastNumber = 0;
    QTimer progress;                        ///< while a list is read: how far it is. While one is whole: whether the vehicle is lost,
                                            ///< which the engine says of the parameters only when it is back. Everything else it says by itself
    bool progressAsked = false;
};

EngineParams::EngineParams(EngineHost *host, const QString &storeFolder, QObject *parent)
    : QObject(parent)
    , _d(std::make_unique<Private>())
{
    _d->host = host;
    _d->mailbox->owner = this;
    _d->progress.setInterval(kProgressMsecs);
    (void) connect(&_d->progress, &QTimer::timeout, this, &EngineParams::_askProgress);
    (void) connect(host, &EngineHost::stateChanged, this, &EngineParams::_hostChanged);

    if (!QDir().mkpath(storeFolder)) {
        qCWarning(EngineParamsLog) << "no folder for the parameters of PX4:" << storeFolder;
    }
    (void) host->post([mailbox = _d->mailbox, folder = QDir(storeFolder)](EngineParts &parts) {
        dh::Params::Store store;
        store.read = [folder](const std::string &key) -> std::optional<std::string> {
            QFile file(folder.filePath(QString::fromStdString(key)));
            if (!file.open(QIODevice::ReadOnly)) {
                return std::nullopt;
            }
            return file.readAll().toStdString();
        };
        store.write = [folder](const std::string &key, const std::string &text) {
            QSaveFile file(folder.filePath(QString::fromStdString(key)));
            if (!file.open(QIODevice::WriteOnly) || file.write(text.data(), qint64(text.size())) != qint64(text.size()) || !file.commit()) {
                qCWarning(EngineParamsLog) << "the parameters were not kept:" << file.errorString();       // they are read from the vehicle next time
            }
        };
        parts.params.useStore(std::move(store));
        parts.params.onState([mailbox, &parts](const dh::Params::StateChange &change) {
            if (change.state == dh::Params::State::None) {
                return;
            }
            mailbox->post([systemId = change.systemId, news = newsOf(parts.params, change.systemId, change.state, change.why)](EngineParams &params) {
                params._give(systemId, news);
            });
        });
        parts.params.onChanged([mailbox](const dh::Params::Changed &change) {
            if (const auto value = paramForApp(change.now.type, change.now.value)) {
                mailbox->post([systemId = change.systemId, name = QString::fromStdString(change.name), value = *value](EngineParams &params) {
                    params._changed(systemId, name, value);
                });
            }
        });
    });
    ParameterTransfer::setInstance(this);
}

EngineParams::~EngineParams()
{
    if (ParameterTransfer::instance() == this) {
        ParameterTransfer::setInstance(nullptr);
    }
    {
        const std::lock_guard lock(_d->mailbox->mutex);
        _d->mailbox->owner = nullptr;
    }
    _endAll(tr("The engine of DroneHub is not running. Start the app again"));      // a vehicle may outlive this
}

void EngineParams::watch(int vehicleId, QObject *receiver, std::function<void(const News &)> news)
{
    std::erase_if(_d->watches, [](const auto &entry) { return !entry.second.receiver; });
    Private::Watch watch;
    watch.receiver = receiver;
    watch.news = std::move(news);
    _d->watches[vehicleId] = std::move(watch);
}

void EngineParams::load(int vehicleId, From from)
{
    const auto found = _d->watches.find(vehicleId);
    if (found == _d->watches.end()) {
        qCWarning(EngineParamsLog) << "nobody watches vehicle" << vehicleId;
        return;
    }
    Private::Watch &watch = found->second;
    watch.on = true;
    watch.state = State::Loading;
    const dh::Params::From source = from == From::Vehicle ? dh::Params::From::Vehicle
                                  : from == From::OnlyStore ? dh::Params::From::CacheOnly : dh::Params::From::Cache;
    const bool posted = _d->host && _d->host->post([mailbox = _d->mailbox, systemId = uint8_t(vehicleId), source](EngineParts &parts) {
        parts.params.load(systemId, source);
        mailbox->post([systemId, news = newsOf(parts.params, systemId, dh::Params::State::Loading, {})](EngineParams &params) { params._begun(systemId, news); });
    });
    if (posted) {
        ++watch.asked;
        _d->progress.start();
    } else {
        (void) QMetaObject::invokeMethod(this, &EngineParams::_hostChanged, Qt::QueuedConnection);
    }
}

void EngineParams::read(int vehicleId, const QString &name, QObject *receiver, std::function<void(const std::optional<Value> &value, const QString &why)> reply)
{
    const int number = ++_d->lastNumber;
    _d->reads[number] = {vehicleId, name, receiver, std::move(reply)};
    const bool posted = _d->host && _d->host->post([mailbox = _d->mailbox, number, systemId = uint8_t(vehicleId), name = name.toStdString()](EngineParts &parts) {
        parts.params.read(systemId, name, [mailbox, number](const dh::Params::ReadResult &result) {
            const std::optional<Value> value = result.param ? paramForApp(result.param->type, result.param->value) : std::nullopt;
            mailbox->post([number, value, why = value ? QString() : textOf(result.why)](EngineParams &params) { params._endRead(number, value, why); });
        });
    });
    if (!posted) {
        (void) QMetaObject::invokeMethod(this, [this, number]() { _endRead(number, std::nullopt, _whyNotRunning()); }, Qt::QueuedConnection);
    }
}

void EngineParams::write(int vehicleId, const QString &name, const Value &value, When when, QObject *receiver,
                         std::function<void(const std::optional<Value> &now, const QString &why)> reply)
{
    dh::Params::Change change{name.toStdString(), {}, {}};
    const auto number = paramForEngine(value);
    if (number) {
        change.value = *number;
    }
    if (const auto watch = _d->watches.find(vehicleId); watch != _d->watches.end() && watch->second.state != State::Complete) {
        // The list may be old. What the user has seen is what the vehicle has said last, or what is being written before this
        std::optional<Value> shown;
        if (watch->second.list.contains(name)) {
            shown = watch->second.list.value(name);
        }
        for (const auto &[before, write] : _d->writes) {
            if (write.vehicleId == vehicleId && write.name == name) {
                shown = write.value;
            }
        }
        if (shown) {
            change.shown = paramForEngine(*shown);
        }
    }

    const int id = ++_d->lastNumber;
    _d->writes[id] = {vehicleId, name, value, receiver, std::move(reply)};
    if (!number) {
        (void) QMetaObject::invokeMethod(this, [this, id]() { _endWrite(id, std::nullopt, tr("It is not a value that this parameter can have")); }, Qt::QueuedConnection);
        return;
    }
    const auto condition = when == When::OnlyDisarmed ? dh::Params::When::OnlyDisarmed : dh::Params::When::Always;
    const bool posted = _d->host && _d->host->postOrder([mailbox = _d->mailbox, id, systemId = uint8_t(vehicleId), change, condition](EngineParts &parts) {
        parts.params.write(systemId, {change}, [mailbox, id, systemId, &parts](const dh::Params::WriteResult &result) {
            const dh::Params::Written &written = result.front();        // there was one change
            const auto param = parts.params.param(systemId, written.name);
            const std::optional<Value> now = param ? paramForApp(param->type, param->value) : std::nullopt;
            mailbox->post([id, now, why = textOf(written)](EngineParams &params) { params._endWrite(id, now, why); });
        }, condition);
    }, [mailbox = _d->mailbox, id]() {
        mailbox->post([id](EngineParams &params) { params._endWrite(id, std::nullopt, tr("The engine has come to it too late. Nothing was sent")); });
    });
    if (!posted) {
        (void) QMetaObject::invokeMethod(this, [this, id]() { _endWrite(id, std::nullopt, tr("%1. Nothing was sent").arg(_whyNotRunning())); }, Qt::QueuedConnection);
    }
}

/// The engine has begun what load() has asked for. From now on what it says is about that
void EngineParams::_begun(int vehicleId, News news)
{
    const auto found = _d->watches.find(vehicleId);
    if (found == _d->watches.end() || found->second.asked == 0) {
        return;         // of a vehicle that is gone
    }
    --found->second.asked;
    _give(vehicleId, std::move(news));
}

void EngineParams::_give(int vehicleId, News news)
{
    const auto found = _d->watches.find(vehicleId);
    if (found == _d->watches.end() || !found->second.on || found->second.asked > 0) {
        return;
    }
    Private::Watch &watch = found->second;
    watch.state = news.state;
    watch.whole = news.whole;
    watch.why = news.why;
    if (news.list) {
        watch.list = *news.list;
    }
    if ((news.state == State::Loading) || (news.state == State::Complete)) {
        _d->progress.start();
    }
    if (watch.receiver) {
        const auto tell = watch.news;       // who is told may do anything
        tell(news);
    }
}

void EngineParams::_changed(int vehicleId, const QString &name, const Value &value)
{
    const auto found = _d->watches.find(vehicleId);
    if (found == _d->watches.end() || !found->second.on || found->second.asked > 0) {
        return;
    }
    Private::Watch &watch = found->second;
    if (watch.list.contains(name)) {
        watch.list[name] = value;
    }
    if (watch.receiver) {
        News news;
        news.state = watch.state;
        news.whole = watch.whole;
        news.why = watch.why;
        news.changed.insert(name, value);
        const auto tell = watch.news;
        tell(news);
    }
}

/// Whatever comes first: the answer of the engine, or that it has stopped
void EngineParams::_endRead(int number, const std::optional<Value> &value, const QString &why)
{
    const auto found = _d->reads.find(number);
    if (found == _d->reads.end()) {
        return;
    }
    const Private::Read read = std::move(found->second);
    _d->reads.erase(found);
    if (const auto watch = _d->watches.find(read.vehicleId); value && watch != _d->watches.end() && watch->second.list.contains(read.name)) {
        watch->second.list[read.name] = *value;
    }
    if (read.receiver) {
        read.reply(value, why);
    }
}

/// Whatever comes first, as with a read. Without `now` it is what the vehicle has said last
void EngineParams::_endWrite(int number, const std::optional<Value> &now, const QString &why)
{
    const auto found = _d->writes.find(number);
    if (found == _d->writes.end()) {
        return;
    }
    const Private::Write write = std::move(found->second);
    _d->writes.erase(found);
    std::optional<Value> has = now;
    if (const auto watch = _d->watches.find(write.vehicleId); watch != _d->watches.end() && watch->second.list.contains(write.name)) {
        if (now) {
            watch->second.list[write.name] = *now;
        } else {
            has = watch->second.list.value(write.name);
        }
    }
    if (write.receiver) {
        write.reply(has, why);
    }
}

void EngineParams::_askProgress()
{
    std::vector<uint8_t> asked;
    for (const auto &[vehicleId, watch] : _d->watches) {
        if (watch.receiver && watch.on && ((watch.state == State::Loading) || (watch.state == State::Complete))) {
            asked.push_back(uint8_t(vehicleId));
        }
    }
    if (asked.empty()) {
        _d->progress.stop();
        return;
    }
    if (_d->progressAsked || !_d->host) {
        return;
    }
    _d->progressAsked = _d->host->post([mailbox = _d->mailbox, asked](EngineParts &parts) {
        struct Seen { uint8_t systemId; State before; News news; };
        std::vector<Seen> all;
        for (const uint8_t systemId : asked) {
            const dh::Params::State state = parts.params.status(systemId).state;
            if (state == dh::Params::State::Loading) {
                all.push_back({systemId, State::Loading, newsOf(parts.params, systemId, state, {})});
            } else if (state == dh::Params::State::Complete) {
                if (const auto vehicle = parts.engine.vehicle(systemId); !vehicle || vehicle->lost) {
                    all.push_back({systemId, State::Complete,
                        newsOf(parts.params, systemId, dh::Params::State::Outdated, dh::Params::Why(Reason::Lost, "the vehicle is lost"))});
                }
            }
        }
        mailbox->post([all](EngineParams &params) {
            params._d->progressAsked = false;
            for (const Seen &seen : all) {
                // Not after something newer, which the engine says at the end of the tick
                if (const auto watch = params._d->watches.find(seen.systemId); watch != params._d->watches.end() && watch->second.state == seen.before) {
                    params._give(seen.systemId, seen.news);
                }
            }
        });
    });
}

QString EngineParams::_whyNotRunning() const
{
    if (_d->host && _d->host->state() == EngineHost::State::Running) {
        return tr("The engine of DroneHub does not answer");
    }
    const QString why = _d->host ? _d->host->error() : QString();
    return why.isEmpty() ? tr("The engine of DroneHub is not running. Start the app again")
                         : tr("The engine of DroneHub has failed: %1. Start the app again").arg(why);
}

void EngineParams::_hostChanged()
{
    if (_d->host && _d->host->state() == EngineHost::State::Running) {
        return;
    }
    _endAll(_whyNotRunning());
}

/// Nobody answers any more
void EngineParams::_endAll(const QString &why)
{
    _d->progress.stop();
    std::vector<int> numbers;
    for (const auto &[number, read] : _d->reads) {
        numbers.push_back(number);
    }
    for (const int number : numbers) {
        _endRead(number, std::nullopt, why);
    }
    numbers.clear();
    for (const auto &[number, write] : _d->writes) {
        numbers.push_back(number);
    }
    for (const int number : numbers) {
        _endWrite(number, std::nullopt, tr("%1. It may have the old value or the new one").arg(why));      // it may have been sent
    }
    std::vector<int> vehicles;
    for (const auto &[vehicleId, watch] : _d->watches) {
        vehicles.push_back(vehicleId);
    }
    for (const int vehicleId : vehicles) {
        const auto found = _d->watches.find(vehicleId);
        if (found == _d->watches.end()) {
            continue;
        }
        found->second.asked = 0;            // nobody begins them any more
        News news;
        news.whole = found->second.whole && !found->second.list.isEmpty();
        news.state = news.whole ? State::Outdated : State::Incomplete;
        news.why = why;
        _give(vehicleId, news);
    }
}

QString EngineParams::causeText(int reason)
{
    switch (Reason(reason)) {
    case Reason::NoVehicle:
        return tr("The engine has not heard this vehicle");
    case Reason::Lost:
        return tr("The connection to the vehicle is lost");
    case Reason::TwoAddresses:
        return tr("The vehicle is heard at two addresses. There may be two vehicles with the same number");
    case Reason::AnotherVehicle:
        return tr("Another vehicle with the same number has come");
    case Reason::NotIdentified:
        return tr("After the connection was lost it is not certain that this is the same vehicle");
    case Reason::NoAnswer:
        return tr("The vehicle does not answer");
    case Reason::LinkRefuses:
        return tr("Nothing could be sent over the link");
    case Reason::StoodStill:
        return tr("The engine did not answer for some seconds, and nothing more is written");
    case Reason::CutOften:
        return tr("The connection breaks too often to read all parameters");
    case Reason::WasLost:
        return tr("The connection was lost, and the parameters may have changed meanwhile");
    case Reason::Started:
        return tr("The vehicle has started again since the parameters were read");
    case Reason::Starting:
        return tr("The vehicle is still starting");
    case Reason::OtherCount:
        return tr("The vehicle has more or fewer parameters now");
    case Reason::Cut:
        return tr("The connection was lost while the parameters were read");
    case Reason::WriteUnknown:
        return tr("It is not known whether the vehicle has taken a written parameter");
    case Reason::OtherHash:
        return tr("A parameter of the vehicle has changed, and it is not known which one");
    case Reason::KeepsChanging:
        return tr("The parameters keep changing while they are read");
    case Reason::Interrupted:
        return tr("The reading was interrupted too often");
    case Reason::TooManyNames:
        return tr("More parameters have come than a vehicle can have");
    case Reason::UnknownType:
        return tr("The vehicle has parameters of an unknown type");
    case Reason::UnknownEncoding:
        return tr("It is not known how this autopilot sends whole numbers");
    case Reason::SomeMissing:
        return tr("Some parameters have not come");
    case Reason::NotInStore:
        return tr("The vehicle is armed, and there is no list on this computer that is surely the same");
    case Reason::NoSuchParameter:
        return tr("The vehicle has no such parameter");
    case Reason::NotProven:
        return tr("The vehicle has not confirmed that all parameters are right");
    case Reason::NotRead:
        return tr("The parameters of the vehicle have not been read");
    case Reason::BeingRead:
        return tr("The parameters are being read");
    case Reason::WrongName:
        return tr("No parameter can have this name");
    case Reason::Twice:
        return tr("The parameter is there twice");
    case Reason::CannotHold:
        return tr("The parameter cannot hold exactly this value");
    case Reason::Armed:
        return tr("The vehicle is armed");
    case Reason::MayBeArmed:
        return tr("The vehicle has not been heard for some seconds, and it may be armed");
    case Reason::OtherThanShown:
        return tr("The vehicle has another value than the one that was shown. Look at it and decide again");
    case Reason::StartUnknown:
        return tr("It is not known whether the vehicle has started again since the parameters were read");
    case Reason::NotAllowed:
        return tr("The vehicle does not allow this change now");
    case Reason::NoComponent:
        return tr("The vehicle has no such component");
    case Reason::CannotRead:
        return tr("The vehicle cannot read this parameter");
    case Reason::OutOfRange:
        return tr("The value is outside the limits of the vehicle");
    case Reason::ReadOnly:
        return tr("The parameter cannot be changed");
    case Reason::WrongType:
        return tr("The parameter has another type");
    case Reason::OldValue:
        return tr("The vehicle has kept the old value");
    case Reason::OtherValue:
        return tr("The vehicle has set another value");
    default:
        return QString();       // of the check before arming: not used yet
    }
}
