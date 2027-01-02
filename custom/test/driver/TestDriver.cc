/// Lets a test program outside of the app use it: one JSON command per line on stdin, one answer per line on
/// stdout. The commands are described in tools/sitl/README.md and name nothing of QGroundControl, so that
/// another engine can answer the same ones.
///
/// Never part of a release: a build has this file only with -DDRONEHUB_TEST_DRIVER=ON. It opens no port, so
/// even in a test build only the process that started the app can give commands. The app connects by itself to a
/// Pixhawk on USB and to UDP 14550; the driver stops that, so that a test never writes to a real vehicle.

#include <QtCore/QCoreApplication>
#include <QtCore/QDeadlineTimer>
#include <QtCore/QFile>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSocketNotifier>
#include <QtCore/QTemporaryDir>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtGui/QGuiApplication>
#include <QtGui/QTextDocumentFragment>
#include <QtGui/QWindow>
#include <QtPositioning/QGeoCoordinate>
#include <QtQml/QJSValue>
#include <QtQuick/QQuickItem>
#include <QtQuick/QQuickWindow>

#include <cerrno>
#include <cstdio>
#include <cstdlib>

#include <memory>
#include <stdexcept>
#include <type_traits>

#include <poll.h>
#include <unistd.h>

#include "AppMessages.h"
#include "CustomPlugin.h"
#ifdef DRONEHUB_ENGINE
#include "EngineCommands.h"
#include "EngineHost.h"
#include "EngineLinks.h"
#include "EngineState.h"
#endif
#include "Fact.h"
#include "FenceCheck.h"
#include "FirmwarePlugin.h"
#include "GeoFenceManager.h"
#include "LinkManager.h"
#include "MissionItem.h"
#include "MissionManager.h"
#include "MultiVehicleManager.h"
#include "ParameterManager.h"
#include "QGCMapEngine.h"
#include "PlanMasterController.h"
#include "QmlObjectListModel.h"
#include "RallyPointManager.h"
#include "SettingsManager.h"
#include "StagedParameters.h"
#include "UDPLink.h"
#include "UnitsSettings.h"
#include "Vehicle.h"
#include "VehicleLinkManager.h"
#include "VideoSettings.h"
#include "VisualMissionItem.h"

namespace {

/// Also what tools/check-no-test-driver.sh looks for in a binary: plain chars, and used below, so it is kept
constexpr const char kMarker[] = "DRONEHUB_TEST_DRIVER_BUILD";

/// Runs in the destructor of QCoreApplication, when the members of QGCApplication are gone already. A thread that still
/// posts events then reads them (QGCApplication::compressEvent): a crash, but only when the moment is right
void noThreadOfTheMapAtTheEnd()
{
    const QList<QThread*> threads = getQGCMapEngine()->findChildren<QThread*>();
    for (const QThread *const thread : threads) {
        if (thread->isRunning()) {
            (void) std::fprintf(stderr, "ERROR: a thread of the map outlives the application\n");
            (void) std::fflush(stderr);
            std::_Exit(98);
        }
    }
}

class TestDriver : public QObject
{
public:
    explicit TestDriver(QObject *parent)
        : QObject(parent)
        , _stdin(QSocketNotifier::Read)      // off until the end of the constructor
    {
        qAddPostRoutine(noThreadOfTheMapAtTheEnd);
        LinkManager::instance()->setConnectionsSuspended(QStringLiteral("test driver"));
        // The app also waits for video on UDP 5600. Without GStreamer (sitl.yml) Qt opens it, for 20 s, and the app
        // cannot end before that. No scenario is about video. Only for this run: a SettingsFact stores each change
        // through a connection to itself, and without it the settings of the user keep their video source.
        Fact *const videoSource = SettingsManager::instance()->videoSettings()->videoSource();
        (void) disconnect(videoSource, &Fact::rawValueChanged, videoSource, nullptr);
        videoSource->setRawValue(QString::fromUtf8(VideoSettings::videoDisabled));
        (void) connect(&_stdin, &QSocketNotifier::activated, this, [this]() { _read(); });
        _answer({{QStringLiteral("ready"), QString::fromLatin1(kMarker)}});
        // Without a test program stdin is often /dev/null. Linux reads its end there (_read); poll() of macOS, which
        // Qt uses, does not take it at all. Both are the end of stdin.
        if (_canWaitForStdin()) {
            _stdin.setSocket(STDIN_FILENO);
            _stdin.setEnabled(true);
        } else {
            _quit();
        }
    }

private:
    static bool _canWaitForStdin()
    {
        pollfd descriptor{STDIN_FILENO, POLLIN, 0};
        return (::poll(&descriptor, 1, 0) >= 0 || errno == EINTR) && !(descriptor.revents & POLLNVAL);
    }

    void _read()
    {
        char data[4096];
        const ssize_t size = ::read(STDIN_FILENO, data, sizeof(data));
        if (size < 0 && (errno == EINTR || errno == EAGAIN)) {
            return;
        }
        if (size <= 0) {        // the test program is gone
            _quit();
            return;
        }
        _buffer.append(data, size);
        for (qsizetype end = _buffer.indexOf('\n'); end >= 0; end = _buffer.indexOf('\n')) {
            const QByteArray line = _buffer.left(end).trimmed();
            _buffer.remove(0, end + 1);
            if (!line.isEmpty()) {
                _command(line);
            }
        }
    }

    void _command(const QByteArray &line)
    {
        const QJsonObject command = QJsonDocument::fromJson(line).object();
        const QString name = command.value(QStringLiteral("cmd")).toString();
        if (name == QStringLiteral("quit")) {
            _answer({{QStringLiteral("ok"), true}});
            _quit();
        } else if (_busy) {
            _refuse(QStringLiteral("busy"));
        } else if (name == QStringLiteral("connect")) {
            _connect(command.value(QStringLiteral("udp_port")).toInt(), command.value(QStringLiteral("units")).toString(),
                     command.value(QStringLiteral("elrs_rate")).toString());
        } else if (name == QStringLiteral("connect_another")) {
            _connectAnother(command.value(QStringLiteral("udp_port")).toInt());
        } else if (name == QStringLiteral("second_way")) {
            _secondWay(command.value(QStringLiteral("udp_port")).toInt());
        } else if (name == QStringLiteral("use_vehicle")) {
            _useVehicle(command.value(QStringLiteral("id")).toInt());
        } else if (name == QStringLiteral("select_vehicles")) {
            _selectVehicles();
        } else if (name == QStringLiteral("disconnect")) {
            _disconnect(command.value(QStringLiteral("id")).toInt());
        } else if (name == QStringLiteral("set_params")) {
            _setParams(command.value(QStringLiteral("values")).toObject(), command.value(QStringLiteral("in_flight")).toBool());
        } else if (name == QStringLiteral("upload_mission")) {
            _uploadMission(command);
        } else if (name == QStringLiteral("params")) {
            _params();
        } else if (name == QStringLiteral("download_mission")) {
            _downloadMission();
        } else if (name == QStringLiteral("fence_warning")) {
            _fenceWarning();
        } else if (name == QStringLiteral("plan_warning")) {
            _answer({{QStringLiteral("ok"), true}, {QStringLiteral("warning"), _shownPlanWarning()}});
        } else if (name == QStringLiteral("resume_mission")) {
            _resumeMission(command[QStringLiteral("item")].toInt());
        } else if (name == QStringLiteral("arm_dialog")) {
            _armDialog();
        } else if (name == QStringLiteral("act")) {
            _act(command);
        } else if (name == QStringLiteral("agree")) {
            _busy = true;
            _agree(command, QDeadlineTimer(qint64(command.value(QStringLiteral("within")).toDouble() * 1000)));
        } else if (name == QStringLiteral("state")) {
            _state();
        } else if (name == QStringLiteral("status_menu")) {
            _statusMenu();
        } else if (name == QStringLiteral("break_engine")) {
            _breakEngine();
        } else if (name == QStringLiteral("hang")) {
            _hang(command.value(QStringLiteral("seconds")).toInt());
        } else if (name == QStringLiteral("close_messages")) {
            _closeMessages();
        } else {
            _refuse(QStringLiteral("unknown command: ") + name);
        }
    }

    /// The units that the user has chosen. Before the vehicle: its values take them when they are made. Never left to the
    /// app, whose first choice follows the computer
    static bool _setUnits(const QString &name)
    {
        const bool metric = name == QStringLiteral("metric");
        if (!metric && name != QStringLiteral("imperial")) {
            return false;
        }
        UnitsSettings *const units = SettingsManager::instance()->unitsSettings();
        units->verticalDistanceUnits()->setRawValue(metric ? UnitsSettings::VerticalDistanceUnitsMeters : UnitsSettings::VerticalDistanceUnitsFeet);
        units->horizontalDistanceUnits()->setRawValue(metric ? UnitsSettings::HorizontalDistanceUnitsMeters : UnitsSettings::HorizontalDistanceUnitsFeet);
        units->speedUnits()->setRawValue(metric ? UnitsSettings::SpeedUnitsMetersPerSecond : UnitsSettings::SpeedUnitsMilesPerHour);
        return true;
    }

    /// Answers when the app has read the vehicle: all parameters, then its plan
    void _connect(int port, const QString &units, const QString &elrsRate)
    {
        if (port <= 0 || port > 65535) {
            _refuse(QStringLiteral("no udp_port"));
            return;
        }
        if (!LinkManager::instance()->links().isEmpty()) {  // made before the driver could stop it
            _refuse(QStringLiteral("the app has another connection already"));
            return;
        }
        if (!_setUnits(units)) {
            _refuse(QStringLiteral("units: metric or imperial"));
            return;
        }
        auto *const configuration = new UDPConfiguration(QStringLiteral("test"));
        configuration->setLocalPort(static_cast<quint16>(port));
        configuration->setElrsRate(elrsRate);
        SharedLinkConfigurationPtr shared(configuration);
        MultiVehicleManager *const vehicles = MultiVehicleManager::instance();
        _busy = true;
        _waiting = connect(vehicles, &MultiVehicleManager::parameterReadyVehicleAvailableChanged, this, [this, vehicles](bool ready) {
            if (!ready) {
                return;
            }
            (void) disconnect(_waiting);
            Vehicle *const vehicle = vehicles->activeVehicle();
            if (vehicle->initialPlanRequestComplete()) {
                _reportConnected(vehicle);
                return;
            }
            _waiting = connect(vehicle, &Vehicle::initialPlanRequestCompleteChanged, this, [this, vehicle]() {
                (void) disconnect(_waiting);
                _reportConnected(vehicle);
            }, Qt::QueuedConnection);
        });
        LinkManager::instance()->setConnectionsAllowed();
        const bool connected = LinkManager::instance()->createConnectedLink(shared);
        LinkManager::instance()->setConnectionsSuspended(QStringLiteral("test driver"));
        _configuration = shared;
        if (!connected) {
            (void) disconnect(_waiting);
            _busy = false;
            _refuse(QStringLiteral("cannot open the port"));
        }
    }

    /// A second vehicle on a link of its own, while the first one stays the one in use. Answers when its plan is read, too
    void _connectAnother(int port)
    {
        MultiVehicleManager *const vehicles = MultiVehicleManager::instance();
        if (port <= 0 || port > 65535 || !_configuration || _another || vehicles->vehicles()->count() != 1) {
            _refuse(QStringLiteral("needs a udp_port and one vehicle"));
            return;
        }
        auto *const configuration = new UDPConfiguration(QStringLiteral("test 2"));
        configuration->setLocalPort(static_cast<quint16>(port));
        SharedLinkConfigurationPtr shared(configuration);
        _busy = true;
        _waiting = connect(vehicles, &MultiVehicleManager::vehicleAdded, this, [this](Vehicle *vehicle) {
            (void) disconnect(_waiting);
            _waiting = connect(vehicle, &Vehicle::initialPlanRequestCompleteChanged, this, [this, vehicle]() {
                (void) disconnect(_waiting);
                _reportConnected(vehicle);
            }, Qt::QueuedConnection);
        });
        LinkManager::instance()->setConnectionsAllowed();
        const bool connected = LinkManager::instance()->createConnectedLink(shared);
        LinkManager::instance()->setConnectionsSuspended(QStringLiteral("test driver"));
        _another = shared;
        if (!connected) {
            (void) disconnect(_waiting);
            _busy = false;
            _refuse(QStringLiteral("cannot open the port"));
        }
    }

    /// Another link to the same vehicle, as ELRS beside Wi-Fi. Answers at once: `ways` of the state says when the vehicle is heard there
    void _secondWay(int port)
    {
        if (port <= 0 || port > 65535 || !_configuration || _another || MultiVehicleManager::instance()->vehicles()->count() != 1) {
            _refuse(QStringLiteral("needs a udp_port and one vehicle"));
            return;
        }
        auto *const configuration = new UDPConfiguration(QStringLiteral("second"));
        configuration->setLocalPort(static_cast<quint16>(port));
        _another = SharedLinkConfigurationPtr(configuration);
        LinkManager::instance()->setConnectionsAllowed();
        const bool connected = LinkManager::instance()->createConnectedLink(_another);
        LinkManager::instance()->setConnectionsSuspended(QStringLiteral("test driver"));
        if (connected) {
            _answer({{QStringLiteral("ok"), true}});
        } else {
            _refuse(QStringLiteral("cannot open the port"));
        }
    }

    /// The links on which the vehicle is heard now, by name, the one that messages go to first
    static QJsonArray _ways(Vehicle *vehicle)
    {
        const VehicleLinkManager *const links = vehicle->vehicleLinkManager();
        const QStringList names = links->linkNames();
        const QStringList lost = links->linkStatuses();     // empty for one that is heard
        QJsonArray ways;
        for (qsizetype i = 0; i < names.size(); ++i) {
            if (!lost.value(i).isEmpty()) {
                continue;
            }
            if (names[i] == links->primaryLinkName()) {
                ways.prepend(names[i]);
            } else {
                ways.append(names[i]);
            }
        }
        return ways;
    }

    /// The warnings in the list of the links
    static QJsonArray _linkWarnings()
    {
#ifdef DRONEHUB_ENGINE
        const EngineLinks *const links = qobject_cast<CustomPlugin *>(QGCCorePlugin::instance())->engineLinks();
        return links ? QJsonArray::fromStringList(links->state()->warnings()) : QJsonArray();
#else
        return {};
#endif
    }

    /// The thread of the screen stands still, as with a fault in its code. Nothing is answered until it goes on
    void _hang(int seconds)
    {
        if (seconds <= 0 || seconds > 60) {
            _refuse(QStringLiteral("seconds: 1 to 60"));
            return;
        }
        _answer({{QStringLiteral("ok"), true}});
        QThread::sleep(static_cast<unsigned long>(seconds));
    }

    /// The way of the vehicle list in the toolbar. Answers when the app shows this vehicle
    void _useVehicle(int id)
    {
        MultiVehicleManager *const vehicles = MultiVehicleManager::instance();
        Vehicle *const vehicle = vehicles->getVehicleById(id);
        if (!vehicle || vehicle == vehicles->activeVehicle()) {
            _refuse(QStringLiteral("no other vehicle with this id"));
            return;
        }
        _busy = true;
        _waiting = connect(vehicles, &MultiVehicleManager::parameterReadyVehicleAvailableChanged, this, [this, vehicles, vehicle](bool ready) {
            if (ready && vehicles->activeVehicle() == vehicle) {
                (void) disconnect(_waiting);
                _reportConnected(vehicle);
            }
        }, Qt::QueuedConnection);
        vehicles->setActiveVehicle(vehicle);
    }

    /// All of them, as in the list of vehicles of the Fly view
    void _selectVehicles()
    {
        MultiVehicleManager *const vehicles = MultiVehicleManager::instance();
        for (int i = 0; i < vehicles->vehicles()->count(); ++i) {
            vehicles->selectVehicle(vehicles->vehicles()->value<Vehicle*>(i)->id());
        }
        _answer({{QStringLiteral("ok"), true}, {QStringLiteral("selected"), vehicles->selectedVehicles()->count()}});
    }

    /// Closes the link of one vehicle. Answers at once: the app deletes the vehicle a moment later
    void _disconnect(int id)
    {
        Vehicle *const vehicle = MultiVehicleManager::instance()->getVehicleById(id);
        for (const SharedLinkConfigurationPtr &configuration : {_configuration, _another}) {
            if (vehicle && configuration && configuration->link() && vehicle->vehicleLinkManager()->containsLink(configuration->link())) {
                configuration->link()->disconnect();
                _answer({{QStringLiteral("ok"), true}});
                return;
            }
        }
        _refuse(QStringLiteral("no vehicle with this id on a test link"));
    }

    void _reportConnected(Vehicle *vehicle)
    {
        if (!_busy) {
            return;
        }
        _busy = false;
        _answer({{QStringLiteral("ok"), true},
                 {QStringLiteral("params"), vehicle->parameterManager()->parameterNames(ParameterManager::defaultComponentId).count()}});
    }

    /// The vehicle that commands may write to, otherwise null and the command is refused
    Vehicle *_testVehicle()
    {
        Vehicle *const vehicle = MultiVehicleManager::instance()->activeVehicle();
        if (!vehicle || !vehicle->parameterManager()->parametersReady()) {
            _refuse(QStringLiteral("no vehicle"));
            return nullptr;
        }
        const auto on = [vehicle](const SharedLinkConfigurationPtr &configuration) {
            return configuration && configuration->link() && vehicle->vehicleLinkManager()->containsLink(configuration->link());
        };
        if (!on(_configuration) && !on(_another)) {
            _refuse(QStringLiteral("the vehicle is not on the test link"));
            return nullptr;
        }
        return vehicle;
    }

    /// The way of the setup pages: into the list of changes, then "Write to vehicle"
    /// inFlight: the way of the tuning pages, for the gains of a flying vehicle
    void _setParams(const QJsonObject &values, bool inFlight)
    {
        Vehicle *const vehicle = _testVehicle();
        if (!vehicle) {
            return;
        }
        auto *const plugin = qobject_cast<CustomPlugin*>(CustomPlugin::instance());
        auto *const staged = plugin ? qobject_cast<StagedParameters*>(plugin->stagedParameters()) : nullptr;
        if (!staged) {
            _refuse(QStringLiteral("no list of changes"));
            return;
        }
        staged->init();
        staged->discardAll();
        for (auto it = values.constBegin(); it != values.constEnd(); ++it) {
            ParameterManager *const parameters = vehicle->parameterManager();
            QString error = QStringLiteral("no such parameter");
            if (parameters->parameterExists(ParameterManager::defaultComponentId, it.key())) {
                error = staged->setRaw(parameters->getParameter(ParameterManager::defaultComponentId, it.key()), it.value().toDouble());
            }
            if (!error.isEmpty()) {
                staged->discardAll();
                _refuse(it.key() + QStringLiteral(": ") + error);
                return;
            }
        }
        if (const QString obstacle = inFlight ? staged->flightObstacle() : QString(); !obstacle.isEmpty()) {
            staged->discardAll();
            _refuse(obstacle);
            return;
        }
        _busy = true;
        // Queued: write() reports changes also before it has started, and the answer is for the end of the run
        _waiting = connect(staged, &StagedParameters::changed, this, [this, staged, values]() { _reportWritten(staged, values); }, Qt::QueuedConnection);
        inFlight ? staged->writeInFlight() : staged->write();
        _reportWritten(staged, values);     // nothing to write: no signal
    }

    void _reportWritten(const StagedParameters *staged, const QJsonObject &values)
    {
        if (!_busy || staged->writing()) {
            return;
        }
        (void) disconnect(_waiting);
        _busy = false;
        QJsonArray notWritten;  // sent, but the vehicle has not confirmed it
        QJsonArray notSent;     // the run has stopped before it
        for (const QVariant &item : staged->changes()) {
            const QVariantMap change = item.toMap();
            QJsonArray &list = change.value(QStringLiteral("error")).toString().isEmpty() ? notSent : notWritten;
            list.append(change.value(QStringLiteral("name")).toString());
        }
        QJsonArray written;
        for (const QString &name : values.keys()) {
            if (!notWritten.contains(name) && !notSent.contains(name)) {
                written.append(name);
            }
        }
        _answer({{QStringLiteral("ok"), !staged->failed() && notWritten.isEmpty() && notSent.isEmpty()},
                 {QStringLiteral("written"), written},
                 {QStringLiteral("not_written"), notWritten},
                 {QStringLiteral("not_sent"), notSent},
                 {QStringLiteral("message"), staged->message()}});
    }

    /// Every parameter as the app has it now, nothing is read for it
    void _params()
    {
        const Vehicle *const vehicle = _testVehicle();
        if (!vehicle) {
            return;
        }
        ParameterManager *const parameters = vehicle->parameterManager();
        QJsonObject values;
        for (const QString &name : parameters->parameterNames(ParameterManager::defaultComponentId)) {
            values.insert(name, QJsonValue::fromVariant(parameters->getParameter(ParameterManager::defaultComponentId, name)->rawValue()));
        }
        _answer({{QStringLiteral("ok"), parameters->parametersCurrent() && !parameters->missingParameters()}, {QStringLiteral("values"), values}});
    }

    /// The way of Plan View: "Download". Answers with what the app has got, item by item
    void _downloadMission()
    {
        Vehicle *const vehicle = _testVehicle();
        if (!vehicle) {
            return;
        }
        const std::shared_ptr<PlanMasterController> plan(new PlanMasterController(), [](PlanMasterController *controller) { controller->deleteLater(); });
        plan->setFlyView(false);
        plan->start();
        if (plan->syncInProgress()) {
            _refuse(QStringLiteral("another transfer is going on"));
            return;
        }
        auto *const context = new QObject(this);
        const auto messages = std::make_shared<QStringList>();
        const auto watch = [context, messages](auto *manager, const QString &part) {
            using Manager = std::remove_pointer_t<decltype(manager)>;
            (void) connect(manager, &Manager::error, context, [messages, part](int, const QString &message) {
                messages->append(part + QStringLiteral(": ") + message);
            });
        };
        watch(vehicle->missionManager(), QStringLiteral("mission"));
        watch(vehicle->geoFenceManager(), QStringLiteral("fence"));
        watch(vehicle->rallyPointManager(), QStringLiteral("rally"));
        _busy = true;
        // The rally points come last
        (void) connect(vehicle->rallyPointManager(), &RallyPointManager::loadComplete, context, [this, context, plan, messages, vehicle]() {
            context->deleteLater();
            _busy = false;
            _answer({{QStringLiteral("ok"), messages->isEmpty()},
                     {QStringLiteral("message"), messages->join(QStringLiteral("; "))},
                     {QStringLiteral("mission"), _items(vehicle->missionManager())},
                     {QStringLiteral("fence"), _items(vehicle->geoFenceManager())},
                     {QStringLiteral("rally"), _items(vehicle->rallyPointManager())}});
        }, Qt::QueuedConnection);
        plan->loadFromVehicle();
    }

    static QJsonArray _items(PlanManager *manager)
    {
        QJsonArray items;
        for (const MissionItem *const item : manager->missionItems()) {
            items.append(QJsonObject{{QStringLiteral("seq"), item->sequenceNumber()},
                                     {QStringLiteral("command"), item->command()},
                                     {QStringLiteral("frame"), item->frame()},
                                     {QStringLiteral("params"), QJsonArray{item->param1(), item->param2(), item->param3(), item->param4(),
                                                                           item->param5(), item->param6(), item->param7()}}});
        }
        return items;
    }

    /// The way of Plan View: a plan file is opened, then "Upload"
    void _uploadMission(const QJsonObject &command)
    {
        Vehicle *const vehicle = _testVehicle();
        if (!vehicle) {
            return;
        }
        QTemporaryDir folder;
        const QString path = folder.filePath(QStringLiteral("test.plan"));
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) {
            _refuse(QStringLiteral("cannot write the plan file"));
            return;
        }
        (void) file.write(QJsonDocument(_plan(vehicle, command)).toJson());
        file.close();

        const std::shared_ptr<PlanMasterController> plan(new PlanMasterController(), [](PlanMasterController *controller) { controller->deleteLater(); });
        plan->setFlyView(false);
        plan->start();
        plan->loadFromFile(path);
        if (plan->currentPlanFile().isEmpty()) {
            _refuse(QStringLiteral("the app does not open this plan"));
            return;
        }
        if (plan->readyForSaveState() != VisualMissionItem::ReadyForSave
                || plan->missionController()->sendToVehiclePreCheck() != MissionController::SendToVehiclePreCheckStateOk) {
            _refuse(QStringLiteral("the app does not send this plan"));
            return;
        }

        // What the app knows about each part. A part that it has not come to is not uploaded either
        struct Result {
            QStringList uploaded;
            QStringList messages;
        };
        const auto result = std::make_shared<Result>();
        auto *const context = new QObject(this);
        const auto watch = [context, result](auto *manager, const QString &part) {
            using Manager = std::remove_pointer_t<decltype(manager)>;
            (void) connect(manager, &Manager::sendComplete, context, [result, part](bool error) {
                if (!error) {
                    result->uploaded.append(part);
                }
            });
            (void) connect(manager, &Manager::error, context, [result, part](int, const QString &message) {
                result->messages.append(part + QStringLiteral(": ") + message);
            });
        };
        watch(vehicle->missionManager(), QStringLiteral("mission"));
        watch(vehicle->geoFenceManager(), QStringLiteral("fence"));
        watch(vehicle->rallyPointManager(), QStringLiteral("rally"));

        _busy = true;
        // Queued: the signal comes from inside of the controller, which goes with the last copy of `plan`
        (void) connect(plan.get(), &PlanMasterController::uploadFinished, context, [this, context, plan, result](bool success) {
            context->deleteLater();
            _busy = false;
            QJsonArray missing;
            for (const QString &part : {QStringLiteral("mission"), QStringLiteral("fence"), QStringLiteral("rally")}) {
                if (!result->uploaded.contains(part)) {
                    missing.append(part);
                }
            }
            _answer({{QStringLiteral("ok"), success},
                     {QStringLiteral("uploaded"), QJsonArray::fromStringList(result->uploaded)},
                     {QStringLiteral("not_uploaded"), missing},
                     {QStringLiteral("warning"), _shownPlanWarning()},
                     {QStringLiteral("message"), result->messages.join(QStringLiteral("; "))}});
        }, Qt::QueuedConnection);
        plan->sendToVehicle();
        if (!plan->uploading()) {
            context->deleteLater();
            _busy = false;
            _refuse(QStringLiteral("the app did not start the upload"));
        }
    }

    /// As "Resume Mission" of the Fly view does it. `item` as the user counts
    void _resumeMission(int item)
    {
        Vehicle *const vehicle = _testVehicle();
        if (!vehicle) {
            return;
        }
        MissionManager *const manager = vehicle->missionManager();
        auto *const context = new QObject(this);
        const auto ends = [this, context](bool ok) {
            context->deleteLater();
            _busy = false;
            _answer({{QStringLiteral("ok"), ok}});
        };
        _busy = true;
        (void) connect(manager, &MissionManager::resumeMissionReady, context, [ends]() { ends(true); }, Qt::QueuedConnection);
        (void) connect(manager, &MissionManager::resumeMissionUploadFail, context, [ends]() { ends(false); }, Qt::QueuedConnection);
        manager->generateResumeMission(vehicle->apmFirmware() ? item : item - 1);
        if (!manager->inProgress()) {
            context->deleteLater();
            _busy = false;
            _refuse(QStringLiteral("the app did not start the upload"));
        }
    }

    /// What the health indicator of the Fly view shows about a plan that is not complete in the vehicle
    static QString _shownPlanWarning()
    {
        const QQuickItem *const health = _item(QStringLiteral("vehicleHealth"));
        const QString warning = health && health->isVisible() ? health->property("_planWarning").toString() : QString();
        return !warning.isEmpty() && health->property("_reasons").toString().contains(warning) ? warning : QString();
    }

    /// What the health indicator of the Fly view shows about the geofence, without starting a check
    void _fenceWarning()
    {
        if (!_testVehicle()) {
            return;
        }
        const QQuickItem *const health = _item(QStringLiteral("vehicleHealth"));
        const QVariant warning = health ? health->property("_fenceWarning") : QVariant();
        if (!warning.isValid() || !health->isVisible()) {
            _refuse(QStringLiteral("the Fly view shows no health indicator"));
            return;
        }
        _answer({{QStringLiteral("ok"), true}, {QStringLiteral("warning"), warning.toString()}});
    }

    /// The way of the user to "Arm", up to the slide: it is never moved. Answers when the check of the dialog is done
    void _armDialog()
    {
        QQuickWindow *const window = _mainWindow();
        if (!_testVehicle()) {
            return;
        }
        auto *const plugin = qobject_cast<CustomPlugin*>(CustomPlugin::instance());
        auto *const check = plugin ? qobject_cast<FenceCheck*>(plugin->fenceCheck()) : nullptr;
        if (!check || !window) {
            _refuse(QStringLiteral("no check of the geofence"));
            return;
        }
        _busy = true;
        _waiting = connect(check, &FenceCheck::checked, this, [this]() {
            (void) disconnect(_waiting);
            _busy = false;
            const QQuickItem *const dialog = _item(QStringLiteral("guidedActionConfirm"));
            if (!dialog || !dialog->isVisible()) {
                _refuse(QStringLiteral("the dialog is not open"));
                return;
            }
            _answer({{QStringLiteral("ok"), true},
                     {QStringLiteral("warning"), dialog->property("_fenceWarning").toString()},
                     {QStringLiteral("can_arm"), dialog->property("_blocked").toString().isEmpty()}});
        }, Qt::QueuedConnection);
        (void) QMetaObject::invokeMethod(window, "armVehicleRequest");
    }

    /// The way of the user in the Fly view: the button of the action, then the slide to the end. An action that the app
    /// does not offer now is not sent: "offered" is false. Answers when the app has sent it, not when the vehicle has done it
    void _act(const QJsonObject &command)
    {
        // The keys of the ring of functions (FlyViewCustomLayer.qml)
        static const QHash<QString, QString> keys = {
            {QStringLiteral("arm"), QStringLiteral("arm")},   {QStringLiteral("takeoff"), QStringLiteral("takeoff")},
            {QStringLiteral("land"), QStringLiteral("land")}, {QStringLiteral("rtl"), QStringLiteral("return")},
            {QStringLiteral("goto"), QStringLiteral("goto")}, {QStringLiteral("start_mission"), QStringLiteral("mission")},
            {QStringLiteral("disarm"), QStringLiteral("disarm")}, {QStringLiteral("pause"), QStringLiteral("pause")},
        };
        if (!_testVehicle()) {
            return;
        }
        if (command.value(QStringLiteral("action")).toString() == QStringLiteral("set_mode")) {
            _setMode(command.value(QStringLiteral("mode")).toString());
            return;
        }
        const QString key = keys.value(command.value(QStringLiteral("action")).toString());
        QQuickItem *const ring = _itemWith("_functionState(QVariant)");
        const QQuickItem *const dialog = _item(QStringLiteral("guidedActionConfirm"));
        QObject *const actions = dialog ? dialog->property("guidedController").value<QObject*>() : nullptr;
        if (key.isEmpty() || !ring || !actions) {
            _refuse(QStringLiteral("no such action"));
            return;
        }
        QVariant state;
        (void) QMetaObject::invokeMethod(ring, "_functionState", Q_RETURN_ARG(QVariant, state), Q_ARG(QVariant, key));
        const QVariantMap button = state.value<QJSValue>().toVariant().toMap();
        if (!button.value(QStringLiteral("enabled")).toBool()) {
            QVariant reason;
            (void) QMetaObject::invokeMethod(ring, "_functionReason", Q_RETURN_ARG(QVariant, reason), Q_ARG(QVariant, key));
            _answer({{QStringLiteral("ok"), true}, {QStringLiteral("offered"), false}, {QStringLiteral("message"), reason.toString()}});
            return;
        }
        if (button.value(QStringLiteral("pick")).toBool()) {    // the user picks the point on the map
            const QGeoCoordinate point(command.value(QStringLiteral("lat")).toDouble(), command.value(QStringLiteral("lon")).toDouble());
            (void) QMetaObject::invokeMethod(actions, "confirmAction", Q_ARG(QVariant, button.value(QStringLiteral("action"))),
                                             Q_ARG(QVariant, QVariant::fromValue(point)), Q_ARG(QVariant, QVariant()));
        } else {
            (void) QMetaObject::invokeMethod(ring, "_runFunction", Q_ARG(QVariant, key));
        }
        _busy = true;
        _confirm(command, QDeadlineTimer(5000));    // a mission opens its dialog a second later
    }

    /// A mode of the menu in the toolbar, by what it is used for (as in _state). Does what a tap on it does: the menu itself
    /// is not opened. A mode that is not in the menu is not offered
    void _setMode(const QString &use)
    {
        Vehicle *const vehicle = _testVehicle();
        if (!vehicle) {
            return;
        }
        const FirmwarePlugin *const firmware = vehicle->firmwarePlugin();
        const QHash<QString, QString> modes = {
            {QStringLiteral("hold"), firmware->pauseFlightMode()}, {QStringLiteral("mission"), firmware->missionFlightMode()},
            {QStringLiteral("rtl"), firmware->rtlFlightMode()},    {QStringLiteral("land"), firmware->landFlightMode()},
        };
        const QString mode = modes.value(use);
        if (mode.isEmpty()) {
            _refuse(QStringLiteral("no such mode"));
            return;
        }
        const bool offered = vehicle->flightModeSetAvailable() && vehicle->flightModes().contains(mode);
        if (offered) {
            (void) vehicle->setProperty("flightMode", mode);
        }
        _answer({{QStringLiteral("ok"), true}, {QStringLiteral("offered"), offered}, {QStringLiteral("message"), mode}});
    }

    void _confirm(const QJsonObject &command, const QDeadlineTimer &deadline)
    {
        const QQuickItem *const dialog = _item(QStringLiteral("guidedActionConfirm"));
        if (!dialog || !dialog->isVisible()) {
            if (deadline.hasExpired()) {
                _busy = false;
                _refuse(QStringLiteral("the dialog is not open"));
                return;
            }
            QTimer::singleShot(50, this, [this, command, deadline]() { _confirm(command, deadline); });
            return;
        }
        if (const QString blocked = dialog->property("_blocked").toString(); !blocked.isEmpty()) {     // the slide does not move
            (void) QMetaObject::invokeMethod(_item(QStringLiteral("guidedActionConfirm")), "confirmCancelled", Q_ARG(QVariant, QVariant()));
            _busy = false;
            _answer({{QStringLiteral("ok"), true}, {QStringLiteral("offered"), false}, {QStringLiteral("message"), blocked}});
            return;
        }
        QJsonObject answer{{QStringLiteral("ok"), true},
                           {QStringLiteral("offered"), true},
                           {QStringLiteral("message"), dialog->property("_detail").toString()}};
        const QString altitude = QStringLiteral("altitude");
        QObject *const slider = dialog->property("guidedValueSlider").value<QObject*>();
        if (command.contains(altitude)) {
            const double wanted = command.value(altitude).toDouble();   // the number that the user sees, in the units of the settings
            if (!slider || !slider->property("visible").toBool()) {
                _busy = false;
                _refuse(QStringLiteral("the dialog asks for no altitude"));
                return;
            }
            (void) QMetaObject::invokeMethod(slider, "setCurrentValue", Q_ARG(QVariant, wanted), Q_ARG(QVariant, false));
            (void) slider->setProperty("touched", true);
            QVariant chosen;
            (void) QMetaObject::invokeMethod(slider, "getOutputValue", Q_RETURN_ARG(QVariant, chosen));
            answer.insert(altitude, chosen.toDouble());
        }
        QQuickItem *const slide = _itemWith("accept()", dialog);
        if (!slide) {
            _busy = false;
            _refuse(QStringLiteral("the dialog has no slide"));
            return;
        }
        // Returns when the app has done its part: it can wait for another mode or for the motors first
        (void) QMetaObject::invokeMethod(slide, "accept");
        _busy = false;
        _answer(answer);
    }

    /// What QGC has sent beside the engine, which alone may send it (EngineLinks)
    static QJsonArray _besideEngine()
    {
#ifdef DRONEHUB_ENGINE
        const EngineLinks *const links = qobject_cast<CustomPlugin *>(QGCCorePlugin::instance())->engineLinks();
        return links ? QJsonArray::fromStringList(links->besideEngine()) : QJsonArray();
#else
        return {};
#endif
    }

    /// What the app holds for the state of the vehicle, and what it shows
    /// Off, Running, Stopped or Failed (EngineHost); empty in a build without the engine
    static QString _engineState()
    {
#ifdef DRONEHUB_ENGINE
        const EngineHost *const host = qobject_cast<CustomPlugin *>(QGCCorePlugin::instance())->engineHost();
        return QVariant::fromValue(host->state()).toString();
#else
        return {};
#endif
    }

    /// What the user does when the engine has found changes before it arms: reads them, and presses the button of the card. Only when they are
    /// exactly `lines`; nothing is pressed otherwise
    void _agree(const QJsonObject &command, const QDeadlineTimer &deadline)
    {
#ifdef DRONEHUB_ENGINE
        const EngineCommands *const commands = qobject_cast<CustomPlugin *>(QGCCorePlugin::instance())->engineCommands();
        QQuickItem *const button = _item(QStringLiteral("engineArmConfirm"));
        const bool asks = commands->vehicleId() != 0 && !commands->checking() && button && button->isVisible();
        if (!asks && !deadline.hasExpired()) {
            QTimer::singleShot(50, this, [this, command, deadline]() { _agree(command, deadline); });
            return;
        }
        _busy = false;
        if (!asks) {
            _refuse(QStringLiteral("the app does not ask the user to agree to anything"));
            return;
        }
        const QJsonArray shown = QJsonArray::fromStringList(commands->toConfirm());
        if (shown != command.value(QStringLiteral("lines")).toArray()) {
            _refuse(QStringLiteral("other changes: ") + commands->toConfirm().join(QStringLiteral("; ")));
            return;
        }
        (void) QMetaObject::invokeMethod(button, "click");
        _answer({{QStringLiteral("ok"), true}, {QStringLiteral("lines"), shown}});
#else
        Q_UNUSED(command)
        Q_UNUSED(deadline)
        _busy = false;
        _refuse(QStringLiteral("the app is built without the engine"));
#endif
    }

    /// As a fault in its code would: an exception on its thread
    void _breakEngine()
    {
#ifdef DRONEHUB_ENGINE
        if (qobject_cast<CustomPlugin *>(QGCCorePlugin::instance())->engineHost()->post([](EngineParts &) {
                throw std::runtime_error("broken by the test");
            })) {
            _answer({{QStringLiteral("ok"), true}});
            return;
        }
#endif
        _refuse(QStringLiteral("the engine does not run"));
    }

    void _state()
    {
        Vehicle *const vehicle = _testVehicle();
        if (!vehicle) {
            return;
        }
        const FirmwarePlugin *const firmware = vehicle->firmwarePlugin();
        const QString mode = vehicle->flightMode();
        QJsonArray modes;       // one mode can serve for more: ArduPilot takes off in Guided
        for (const auto &[name, own] : {std::pair(QStringLiteral("takeoff"), firmware->takeOffFlightMode()),
                                        std::pair(QStringLiteral("goto"), firmware->gotoFlightMode()),
                                        std::pair(QStringLiteral("hold"), firmware->pauseFlightMode()),
                                        std::pair(QStringLiteral("mission"), firmware->missionFlightMode()),
                                        std::pair(QStringLiteral("rtl"), firmware->rtlFlightMode()),
                                        std::pair(QStringLiteral("land"), firmware->landFlightMode())}) {
            if (mode == own) {
                modes.append(name);
            }
        }
        // The main status label, by the name of the text that it shows
        QString status;
        if (const QQuickItem *const label = _itemWith("mainStatusText()")) {
            for (const char *const name : {"_commLostText", "_readyToFlyText", "_notReadyToFlyText", "_armedText", "_flyingText", "_landingText"}) {
                if (label->property("text") == label->property(name)) {
                    status = QString::fromLatin1(name).mid(1).chopped(4);
                }
            }
        }
        QVariant shownAltitude;
        if (QQuickItem *const hud = _itemWith("_metricValue(QVariant)")) {
            (void) QMetaObject::invokeMethod(hud, "_metricValue", Q_RETURN_ARG(QVariant, shownAltitude), Q_ARG(QVariant, QStringLiteral("altitude")));
        }
        QJsonArray plansThroughEngine;      // the parts that PlanTransfer sends for this vehicle, and not its own manager
        for (const auto &[name, manager] : {std::pair(QStringLiteral("mission"), static_cast<const PlanManager *>(vehicle->missionManager())),
                                            std::pair(QStringLiteral("fence"), static_cast<const PlanManager *>(vehicle->geoFenceManager())),
                                            std::pair(QStringLiteral("rally"), static_cast<const PlanManager *>(vehicle->rallyPointManager()))}) {
            if (manager->transferred()) {
                plansThroughEngine.append(name);
            }
        }
        QJsonArray messages;
        for (const QObject *const message : _openMessages()) {
            const QVariant text = message->property(message->objectName() == kVehicleMessage ? "criticalVehicleMessage" : "text");
            messages.append(QTextDocumentFragment::fromHtml(text.toString()).toPlainText());
        }
        const QGeoCoordinate position = vehicle->coordinate();
        _answer({{QStringLiteral("ok"), true},
                 {QStringLiteral("armed"), vehicle->armed()},
                 {QStringLiteral("flying"), vehicle->flying()},
                 {QStringLiteral("mode"), modes},
                 {QStringLiteral("mode_name"), mode},
                 {QStringLiteral("altitude"), shownAltitude.toString()},
                 {QStringLiteral("lat"), position.latitude()},
                 {QStringLiteral("lon"), position.longitude()},
                 {QStringLiteral("link_lost"), vehicle->vehicleLinkManager()->communicationLost()},
                 {QStringLiteral("ways"), _ways(vehicle)},
                 {QStringLiteral("link_warnings"), _linkWarnings()},
                 {QStringLiteral("status"), status},
                 {QStringLiteral("engine"), _engineState()},
                 {QStringLiteral("plans_through_engine"), plansThroughEngine},
                 {QStringLiteral("beside_engine"), _besideEngine()},
                 {QStringLiteral("messages"), messages}});
    }

    /// The windows that say something to the user: the one of the app and the one with a critical message of the vehicle
    static QList<QObject*> _openMessages()
    {
        QList<QObject*> messages;
        const QQuickWindow *const window = _mainWindow();
        for (QObject *const object : window ? window->findChildren<QObject*>() : QList<QObject*>()) {
            if ((object->objectName() == kVehicleMessage || QByteArrayView(object->metaObject()->className()).startsWith("QGCSimpleMessageDialog"))
                    && object->property("visible").toBool()) {
                messages.append(object);
            }
        }
        return messages;
    }

    /// The user has read them
    static void _closeMessages()
    {
        for (QObject *const message : _openMessages()) {
            (void) QMetaObject::invokeMethod(message, "close");
        }
        _answer({{QStringLiteral("ok"), true}});
    }

    /// The user taps the main status: the messages of the vehicle and what keeps it from arming
    void _statusMenu()
    {
        QQuickWindow *const window = _mainWindow();
        QQuickItem *const menu = _itemWith("dropMainStatusIndicator()");
        if (!_testVehicle()) {
            return;
        }
        if (!menu || !window) {
            _refuse(QStringLiteral("no status menu"));
            return;
        }
        (void) QMetaObject::invokeMethod(menu, "dropMainStatusIndicator");
        _busy = true;
        QTimer::singleShot(500, this, [this, window]() {    // it opens with an animation
            _busy = false;
            _answer({{QStringLiteral("ok"), true}, {QStringLiteral("shown"), _shownTexts()}});
            (void) QMetaObject::invokeMethod(window, "closeIndicatorDrawer");
        });
    }

    /// Every text that is visible in the main window now
    static QJsonArray _shownTexts()
    {
        const QQuickWindow *const window = _mainWindow();
        QList<QQuickItem*> items = window ? QList<QQuickItem*>{window->contentItem()} : QList<QQuickItem*>();
        QJsonArray texts;
        while (!items.isEmpty()) {
            const QQuickItem *const item = items.takeLast();
            if (!item->isVisible() || item->opacity() <= 0) {
                continue;
            }
            const QVariant text = item->property("text");
            if (text.typeId() == QMetaType::QString && !text.toString().isEmpty()) {
                const QString plain = QTextDocumentFragment::fromHtml(text.toString()).toPlainText().trimmed();
                if (!plain.isEmpty() && !texts.contains(plain)) {
                    texts.append(plain);
                }
            }
            items += item->childItems();
        }
        return texts;
    }

    /// The first item that has this method or signal
    static QQuickItem *_itemWith(const char *method, const QQuickItem *in = nullptr)
    {
        const QQuickWindow *const window = _mainWindow();
        QList<QQuickItem*> items = in ? in->childItems() : window ? window->contentItem()->childItems() : QList<QQuickItem*>();
        while (!items.isEmpty()) {
            QQuickItem *const item = items.takeLast();
            if (item->metaObject()->indexOfMethod(method) >= 0) {
                return item;
            }
            items += item->childItems();
        }
        return nullptr;
    }

    static QQuickWindow *_mainWindow()
    {
        for (QWindow *const window : QGuiApplication::topLevelWindows()) {
            if (window->metaObject()->indexOfMethod("finishCloseProcess()") >= 0) {
                return qobject_cast<QQuickWindow*>(window);
            }
        }
        return nullptr;
    }

    static QQuickItem *_item(const QString &name)
    {
        const QQuickWindow *const window = _mainWindow();
        QList<QQuickItem*> items = window ? QList<QQuickItem*>{window->contentItem()} : QList<QQuickItem*>();
        while (!items.isEmpty()) {
            QQuickItem *const item = items.takeLast();
            if (item->objectName() == name) {
                return item;
            }
            items += item->childItems();
        }
        return nullptr;
    }

    /// The command as a plan file of QGC
    static QJsonObject _plan(const Vehicle *vehicle, const QJsonObject &command)
    {
        const QString version = QStringLiteral("version");
        QJsonArray items;
        for (const QJsonValue &value : command.value(QStringLiteral("mission")).toArray()) {
            const QJsonObject item = value.toObject();
            QJsonArray params = item.value(QStringLiteral("params")).toArray();
            params.append(item.value(QStringLiteral("lat")).toDouble());
            params.append(item.value(QStringLiteral("lon")).toDouble());
            params.append(item.value(QStringLiteral("alt")).toDouble());
            items.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("SimpleItem")},
                                     {QStringLiteral("command"), item.value(QStringLiteral("command"))},
                                     {QStringLiteral("frame"), item.value(QStringLiteral("frame"))},
                                     {QStringLiteral("params"), params},
                                     {QStringLiteral("autoContinue"), true},
                                     {QStringLiteral("doJumpId"), items.count() + 1}});
        }
        QJsonArray polygons;
        QJsonArray circles;
        const QJsonObject fence = command.value(QStringLiteral("fence")).toObject();
        for (const QJsonValue &value : fence.value(QStringLiteral("polygons")).toArray()) {
            polygons.append(QJsonObject{{version, 1},
                                        {QStringLiteral("inclusion"), value.toObject().value(QStringLiteral("inclusion"))},
                                        {QStringLiteral("polygon"), value.toObject().value(QStringLiteral("points"))}});
        }
        for (const QJsonValue &value : fence.value(QStringLiteral("circles")).toArray()) {
            circles.append(QJsonObject{{version, 1},
                                       {QStringLiteral("inclusion"), value.toObject().value(QStringLiteral("inclusion"))},
                                       {QStringLiteral("circle"), QJsonObject{{QStringLiteral("center"), value.toObject().value(QStringLiteral("center"))},
                                                                              {QStringLiteral("radius"), value.toObject().value(QStringLiteral("radius"))}}}});
        }
        return {{QStringLiteral("fileType"), QStringLiteral("Plan")},
                {QStringLiteral("groundStation"), QStringLiteral("test")},
                {version, 1},
                {QStringLiteral("mission"), QJsonObject{{version, 2},
                                                        {QStringLiteral("firmwareType"), vehicle->firmwareType()},
                                                        {QStringLiteral("vehicleType"), vehicle->vehicleType()},
                                                        {QStringLiteral("plannedHomePosition"), command.value(QStringLiteral("home"))},
                                                        {QStringLiteral("items"), items}}},
                {QStringLiteral("geoFence"), QJsonObject{{version, 2}, {QStringLiteral("polygons"), polygons}, {QStringLiteral("circles"), circles}}},
                {QStringLiteral("rallyPoints"), QJsonObject{{version, 2}, {QStringLiteral("points"), command.value(QStringLiteral("rally"))}}}};
    }

    void _refuse(const QString &error) { _answer({{QStringLiteral("ok"), false}, {QStringLiteral("error"), error}}); }

    /// The prefix keeps the answers apart from what libraries print
    static void _answer(const QJsonObject &answer)
    {
        (void) std::fprintf(stdout, "DRIVER %s\n", QJsonDocument(answer).toJson(QJsonDocument::Compact).constData());
        (void) std::fflush(stdout);
    }

    void _quit()
    {
        _stdin.setEnabled(false);
        // The way of the user: the main window closes the connections, then itself, and the app ends with it
        if (QQuickWindow *const window = _mainWindow()) {
            (void) QMetaObject::invokeMethod(window, "finishCloseProcess", Qt::QueuedConnection);
            return;
        }
        QCoreApplication::exit(1);
    }

    static constexpr QLatin1StringView kVehicleMessage{"criticalVehicleMessage_popup"};

    QSocketNotifier         _stdin;
    QByteArray              _buffer;
    SharedLinkConfigurationPtr _configuration;     ///< Of the test link
    SharedLinkConfigurationPtr _another;           ///< Of the link of the second vehicle
    QMetaObject::Connection _waiting;
    bool                    _busy = false;
};

/// Runs when the application object is made; the driver itself starts with the event loop, when QGC is ready.
/// Not with --unittest: nobody gives commands then, and the driver would stop the connections and the video, and end the
/// app at the end of stdin.
void startTestDriver()
{
    QTimer::singleShot(0, qApp, []() {
        if (!QGC::runningUnitTests()) {
            (void) new TestDriver(qApp);
        }
    });
}

} // namespace

Q_COREAPP_STARTUP_FUNCTION(startTestDriver)
