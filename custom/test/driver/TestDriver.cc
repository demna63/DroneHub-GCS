/// Lets a test program outside of the app use it: one JSON command per line on stdin, one answer per line on
/// stdout. The commands are described in tools/sitl/README.md and name nothing of QGroundControl, so that
/// another engine can answer the same ones.
///
/// Never part of a release: a build has this file only with -DDRONEHUB_TEST_DRIVER=ON. It opens no port, so
/// even in a test build only the process that started the app can give commands. The app connects by itself to a
/// Pixhawk on USB and to UDP 14550; the driver stops that, so that a test never writes to a real vehicle.

#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSocketNotifier>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtGui/QGuiApplication>
#include <QtGui/QWindow>
#include <QtQuick/QQuickItem>
#include <QtQuick/QQuickWindow>

#include <cerrno>
#include <cstdio>

#include <memory>
#include <type_traits>

#include <poll.h>
#include <unistd.h>

#include "AppMessages.h"
#include "CustomPlugin.h"
#include "Fact.h"
#include "FenceCheck.h"
#include "GeoFenceManager.h"
#include "LinkManager.h"
#include "MissionManager.h"
#include "MultiVehicleManager.h"
#include "ParameterManager.h"
#include "PlanMasterController.h"
#include "RallyPointManager.h"
#include "SettingsManager.h"
#include "StagedParameters.h"
#include "UDPLink.h"
#include "Vehicle.h"
#include "VehicleLinkManager.h"
#include "VideoSettings.h"
#include "VisualMissionItem.h"

namespace {

/// Also what tools/check-no-test-driver.sh looks for in a binary: plain chars, and used below, so it is kept
constexpr const char kMarker[] = "DRONEHUB_TEST_DRIVER_BUILD";

class TestDriver : public QObject
{
public:
    explicit TestDriver(QObject *parent)
        : QObject(parent)
        , _stdin(QSocketNotifier::Read)      // off until the end of the constructor
    {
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
            _connect(command.value(QStringLiteral("udp_port")).toInt());
        } else if (name == QStringLiteral("set_params")) {
            _setParams(command.value(QStringLiteral("values")).toObject());
        } else if (name == QStringLiteral("upload_mission")) {
            _uploadMission(command);
        } else if (name == QStringLiteral("fence_warning")) {
            _fenceWarning();
        } else if (name == QStringLiteral("arm_dialog")) {
            _armDialog();
        } else {
            _refuse(QStringLiteral("unknown command: ") + name);
        }
    }

    /// Answers when the app has read the vehicle: all parameters, then its plan
    void _connect(int port)
    {
        if (port <= 0 || port > 65535) {
            _refuse(QStringLiteral("no udp_port"));
            return;
        }
        if (!LinkManager::instance()->links().isEmpty()) {  // made before the driver could stop it
            _refuse(QStringLiteral("the app has another connection already"));
            return;
        }
        auto *const configuration = new UDPConfiguration(QStringLiteral("test"));
        configuration->setLocalPort(static_cast<quint16>(port));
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
        if (!_configuration || !_configuration->link() || !vehicle->vehicleLinkManager()->containsLink(_configuration->link())) {
            _refuse(QStringLiteral("the vehicle is not on the test link"));
            return nullptr;
        }
        return vehicle;
    }

    /// The way of the setup pages: into the list of changes, then "Write to vehicle"
    void _setParams(const QJsonObject &values)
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
        _busy = true;
        // Queued: write() reports changes also before it has started, and the answer is for the end of the run
        _waiting = connect(staged, &StagedParameters::changed, this, [this, staged, values]() { _reportWritten(staged, values); }, Qt::QueuedConnection);
        staged->write();
        _reportWritten(staged, values);     // nothing to write: no signal
    }

    void _reportWritten(const StagedParameters *staged, const QJsonObject &values)
    {
        if (!_busy || staged->writing()) {
            return;
        }
        (void) disconnect(_waiting);
        _busy = false;
        QJsonArray notWritten;
        for (const QVariant &change : staged->changes()) {
            notWritten.append(change.toMap().value(QStringLiteral("name")).toString());
        }
        QJsonArray written;
        for (const QString &name : values.keys()) {
            if (!notWritten.contains(name)) {
                written.append(name);
            }
        }
        _answer({{QStringLiteral("ok"), !staged->failed() && notWritten.isEmpty()},
                 {QStringLiteral("written"), written},
                 {QStringLiteral("not_written"), notWritten},
                 {QStringLiteral("message"), staged->message()}});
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
                     {QStringLiteral("message"), result->messages.join(QStringLiteral("; "))}});
        }, Qt::QueuedConnection);
        plan->sendToVehicle();
        if (!plan->uploading()) {
            context->deleteLater();
            _busy = false;
            _refuse(QStringLiteral("the app did not start the upload"));
        }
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

    QSocketNotifier         _stdin;
    QByteArray              _buffer;
    SharedLinkConfigurationPtr _configuration;     ///< Of the test link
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
