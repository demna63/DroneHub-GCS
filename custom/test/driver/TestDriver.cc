/// Lets a test program outside of the app use it: one JSON command per line on stdin, one answer per line on
/// stdout. The commands are described in tools/sitl/README.md and name nothing of QGroundControl, so that
/// another engine can answer the same ones.
///
/// Never part of a release: a build has this file only with -DDRONEHUB_TEST_DRIVER=ON. It opens no port, so
/// even in a test build only the process that started the app can give commands. The app connects by itself to a
/// Pixhawk on USB and to UDP 14550; the driver stops that, so that a test never writes to a real vehicle.

#include <QtCore/QCoreApplication>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSocketNotifier>
#include <QtCore/QTimer>

#include <cerrno>
#include <cstdio>

#include <unistd.h>

#include "CustomPlugin.h"
#include "Fact.h"
#include "LinkManager.h"
#include "MultiVehicleManager.h"
#include "ParameterManager.h"
#include "StagedParameters.h"
#include "UDPLink.h"
#include "Vehicle.h"
#include "VehicleLinkManager.h"

namespace {

/// Also what tools/check-no-test-driver.sh looks for in a binary: plain chars, and used below, so it is kept
constexpr const char kMarker[] = "DRONEHUB_TEST_DRIVER_BUILD";

class TestDriver : public QObject
{
public:
    explicit TestDriver(QObject *parent)
        : QObject(parent)
        , _stdin(STDIN_FILENO, QSocketNotifier::Read)
    {
        LinkManager::instance()->setConnectionsSuspended(QStringLiteral("test driver"));
        (void) connect(&_stdin, &QSocketNotifier::activated, this, [this]() { _read(); });
        _answer({{QStringLiteral("ready"), QString::fromLatin1(kMarker)}});
    }

private:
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
        } else {
            _refuse(QStringLiteral("unknown command: ") + name);
        }
    }

    /// Answers when the app has the vehicle and all of its parameters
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
            _busy = false;
            const ParameterManager *const parameters = vehicles->activeVehicle()->parameterManager();
            _answer({{QStringLiteral("ok"), true},
                     {QStringLiteral("params"), parameters->parameterNames(ParameterManager::defaultComponentId).count()}});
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

    /// The way of the setup pages: into the list of changes, then "Write to vehicle"
    void _setParams(const QJsonObject &values)
    {
        Vehicle *const vehicle = MultiVehicleManager::instance()->activeVehicle();
        auto *const plugin = qobject_cast<CustomPlugin*>(CustomPlugin::instance());
        auto *const staged = plugin ? qobject_cast<StagedParameters*>(plugin->stagedParameters()) : nullptr;
        if (!vehicle || !vehicle->parameterManager()->parametersReady() || !staged) {
            _refuse(QStringLiteral("no vehicle"));
            return;
        }
        if (!_configuration || !_configuration->link() || !vehicle->vehicleLinkManager()->containsLink(_configuration->link())) {
            _refuse(QStringLiteral("the vehicle is not on the test link"));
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
        LinkManager::instance()->disconnectAll();
        QTimer::singleShot(0, qApp, []() { QCoreApplication::exit(0); });
    }

    QSocketNotifier         _stdin;
    QByteArray              _buffer;
    SharedLinkConfigurationPtr _configuration;     ///< Of the test link
    QMetaObject::Connection _waiting;
    bool                    _busy = false;
};

/// Runs when the application object is made; the driver itself starts with the event loop, when QGC is ready
void startTestDriver()
{
    QTimer::singleShot(0, qApp, []() { (void) new TestDriver(qApp); });
}

} // namespace

Q_COREAPP_STARTUP_FUNCTION(startTestDriver)
