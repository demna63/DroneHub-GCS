#include "MAVLinkLib.h"          // before the engine, as in all files that need both (engine.cmake)

#include "EngineParts.h"

#include "Decoder.h"

#include "EngineLinkTest.h"
#include "FreePort.h"

#include "AutoConnectSettings.h"
#include "BluetoothLink.h"
#include "CustomPlugin.h"
#include "ElrsRates.h"
#include "EngineHost.h"
#include "EngineLink.h"
#include "EngineLinks.h"
#include "EngineState.h"
#include "Fact.h"
#include "LinkManager.h"
#include "LogManager.h"
#include "MavlinkSettings.h"
#include "MultiVehicleManager.h"
#include "QmlObjectListModel.h"
#include "SerialLink.h"
#include "SettingsManager.h"
#include "SigningController.h"
#include "TCPLink.h"
#include "UDPLink.h"
#include "Vehicle.h"
#include "VehicleLinkManager.h"
#include "VehicleSigningController.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QRegularExpression>
#include <QtCore/QSettings>
#include <QtCore/QSet>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>
#include <QtNetwork/QUdpSocket>
#include <QtTest/QSignalSpy>
#include <QtTest/QTest>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <future>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

constexpr int kWaitMsecs = 10000;
constexpr uint8_t kVehicle = 1;

CustomPlugin *plugin()
{
    return qobject_cast<CustomPlugin *>(QGCCorePlugin::instance());
}

/// A vehicle that says that it is there, answers who it is and what its clock says, and writes down all that it hears. On a
/// thread of its own: it goes on when the one of the app hangs
class Drone
{
public:
    struct Heard
    {
        Clock::time_point when;
        size_t way;
        uint32_t message;
        uint8_t number;
        uint16_t command;
        uint8_t from;
        uint16_t bytes;
    };

    /// ways: from how many addresses it speaks to that port
    explicit Drone(quint16 port, size_t ways = 1, uint8_t systemId = kVehicle, bool isSigned = false)
        : _port(port), _ways(ways), _systemId(systemId), _signed(isSigned), _speaking(ways), _thread([this]() { _run(); })
    {
    }
    ~Drone()
    {
        _stop = true;
        _thread.join();
    }

    /// Only this many of its addresses go on
    void speakOn(size_t ways)
    {
        _first = 0;
        _speaking = ways;
    }
    /// Only this one goes on, as when a vehicle has moved
    void moveTo(size_t way)
    {
        _speaking = way + 1;
        _first = way;
    }
    /// False: what is sent to it gets lost, but it goes on speaking
    void hears(bool hears) { _hearing = hears; }
    /// It answers one TIMESYNC, and hears nothing after that
    void hearsOnce()
    {
        _once = true;
        _hearing = true;
    }
    /// Its autopilot is silent, and its camera goes on
    void onlyCamera(bool only) { _onlyCamera = only; }
    /// Another vehicle: its clock is another one
    void clockIsAhead(std::chrono::nanoseconds by) { _ahead = by.count(); }

    std::vector<Heard> heard(std::optional<uint32_t> message = {}) const
    {
        const std::lock_guard lock(_mutex);
        std::vector<Heard> result;
        std::copy_if(_heard.begin(), _heard.end(), std::back_inserter(result),
                     [message](const Heard &one) { return !message || one.message == *message; });
        return result;
    }
    int commands(uint16_t command) const
    {
        const std::vector<Heard> all = heard(MAVLINK_MSG_ID_COMMAND_LONG);
        return static_cast<int>(std::count_if(all.begin(), all.end(), [command](const Heard &one) { return one.command == command; }));
    }

private:
    struct Way
    {
        std::unique_ptr<QUdpSocket> socket;
        dh::Decoder decoder;
    };

    void _run()
    {
        std::vector<Way> ways(_ways);
        for (Way &way : ways) {
            way.socket = std::make_unique<QUdpSocket>();
            (void) way.socket->bind(QHostAddress::LocalHost, 0);
        }
        Clock::time_point next = Clock::now();
        while (!_stop) {
            if (Clock::now() >= next) {
                next += 200ms;
                mavlink_message_t message;
                if (_onlyCamera) {
                    (void) mavlink_msg_heartbeat_pack_status(_systemId, MAV_COMP_ID_CAMERA, &_status, &message, MAV_TYPE_CAMERA,
                                                             MAV_AUTOPILOT_INVALID, 0, 0, MAV_STATE_ACTIVE);
                } else {
                    (void) mavlink_msg_heartbeat_pack_status(_systemId, MAV_COMP_ID_AUTOPILOT1, &_status, &message, MAV_TYPE_QUADROTOR,
                                                             MAV_AUTOPILOT_PX4, MAV_MODE_FLAG_CUSTOM_MODE_ENABLED, 0, MAV_STATE_STANDBY);
                }
                for (size_t i = _first; i < _speaking; ++i) {
                    _send(ways[i], message);
                }
            }
            for (size_t i = 0; i < ways.size(); ++i) {
                (void) ways[i].socket->waitForReadyRead(5);
                while (ways[i].socket->hasPendingDatagrams()) {
                    QByteArray data(ways[i].socket->pendingDatagramSize(), Qt::Uninitialized);
                    (void) ways[i].socket->readDatagram(data.data(), data.size());
                    if (!_hearing) {
                        continue;
                    }
                    ways[i].decoder.feed({reinterpret_cast<const uint8_t *>(data.constData()), static_cast<size_t>(data.size())},
                                         [&](const mavlink_message_t &message) { _hears(ways, i, message); });
                }
            }
        }
    }

    void _hears(std::vector<Way> &ways, size_t way, const mavlink_message_t &message)
    {
        const uint16_t command = message.msgid == MAVLINK_MSG_ID_COMMAND_LONG ? mavlink_msg_command_long_get_command(&message) : 0;
        {
            const std::lock_guard lock(_mutex);
            _heard.push_back({Clock::now(), way, message.msgid, message.seq, command, message.sysid,
                              mavlink_msg_get_send_buffer_length(&message)});
        }
        mavlink_message_t answer;
        if (message.msgid == MAVLINK_MSG_ID_TIMESYNC && mavlink_msg_timesync_get_tc1(&message) == 0) {
            const int64_t now = std::chrono::nanoseconds(Clock::now().time_since_epoch()).count() + _ahead;
            (void) mavlink_msg_timesync_pack_status(_systemId, MAV_COMP_ID_AUTOPILOT1, &_status, &answer, now,
                                                    mavlink_msg_timesync_get_ts1(&message), message.sysid, message.compid);
            _send(ways[way], answer);
            if (_once.exchange(false)) {
                _hearing = false;
            }
        }
    }

    void _send(Way &way, mavlink_message_t message)
    {
        uint8_t data[MAVLINK_MAX_PACKET_LEN];
        if (_signed) {
            // As a signed one looks; nobody here checks the signature
            message.incompat_flags |= MAVLINK_IFLAG_SIGNED;
            const uint8_t extra = mavlink_get_msg_entry(message.msgid)->crc_extra;
            const uint8_t head[] {message.len, message.incompat_flags, message.compat_flags, message.seq, message.sysid, message.compid,
                                  static_cast<uint8_t>(message.msgid), static_cast<uint8_t>(message.msgid >> 8),
                                  static_cast<uint8_t>(message.msgid >> 16)};
            uint16_t checksum = crc_calculate(head, sizeof(head));
            crc_accumulate_buffer(&checksum, _MAV_PAYLOAD(&message), message.len);
            crc_accumulate(extra, &checksum);
            message.checksum = checksum;
            mavlink_ck_a(&message) = static_cast<uint8_t>(checksum & 0xFF);
            mavlink_ck_b(&message) = static_cast<uint8_t>(checksum >> 8);
        }
        const uint16_t size = mavlink_msg_to_send_buffer(data, &message);
        (void) way.socket->writeDatagram(reinterpret_cast<const char *>(data), size, QHostAddress::LocalHost, _port);
    }

    const quint16 _port;
    const size_t _ways;
    const uint8_t _systemId;
    const bool _signed;
    std::atomic<size_t> _speaking;
    std::atomic<size_t> _first = 0;
    std::atomic<bool> _hearing = true;
    std::atomic<bool> _once = false;
    std::atomic<bool> _onlyCamera = false;
    std::atomic<int64_t> _ahead = 0;
    mavlink_status_t _status{};
    mutable std::mutex _mutex;
    std::vector<Heard> _heard;
    std::atomic<bool> _stop = false;
    std::thread _thread;            // the last one: it uses all of the others
};

SharedLinkConfigurationPtr udp(quint16 port, const QString &name = QStringLiteral("udp of the test"))
{
    auto *const config = new UDPConfiguration(name);
    config->setDynamic(true);
    config->setLocalPort(port);
    return LinkManager::instance()->addConfiguration(config);
}

SharedLinkConfigurationPtr tcp(quint16 port)
{
    auto *const config = new TCPConfiguration(QStringLiteral("tcp of the test"));
    config->setDynamic(true);
    config->setHost(QStringLiteral("127.0.0.1"));
    config->setPort(port);
    return LinkManager::instance()->addConfiguration(config);
}

Vehicle *vehicleOf(int id = kVehicle)
{
    return MultiVehicleManager::instance()->getVehicleById(id);
}

/// In whole numbers of a time in which so many can come
int countSince(const std::vector<Drone::Heard> &all, Clock::time_point from)
{
    return static_cast<int>(std::count_if(all.begin(), all.end(), [from](const Drone::Heard &one) { return one.when >= from; }));
}

/// A vehicle is deleted some time after it has left the list. Until then the one of the test before takes every link on which its
/// number is heard, and is deleted with it
bool noVehicleIsLeft()
{
    return QTest::qWaitFor([]() {
        const QList<Vehicle *> vehicles = MultiVehicleManager::instance()->findChildren<Vehicle *>();
        const Vehicle *const offline = MultiVehicleManager::instance()->offlineEditingVehicle();       // always there
        return std::all_of(vehicles.begin(), vehicles.end(), [offline](const Vehicle *vehicle) { return vehicle == offline; });
    }, kWaitMsecs);
}

/// The engine hears the vehicle at two addresses. sameId: and knows that these are two vehicles, which takes it a moment longer
bool isInDoubt(EngineHost &host, bool sameId)
{
    std::promise<bool> result;
    if (!host.post([&result, sameId](EngineParts &parts) {
            const auto vehicle = parts.engine.vehicle(kVehicle);
            result.set_value(vehicle && vehicle->twoAddresses && vehicle->sameId == sameId);
        })) {
        return false;
    }
    return result.get_future().get();
}

/// How often the user has read it since clearCapturedMessages()
int timesRead(const QString &text)
{
    const auto messages = LogManager::capturedMessages();
    return static_cast<int>(std::count_if(messages.begin(), messages.end(), [&text](const LogEntry &one) {
        return one.message.contains(QStringLiteral("showAppMessage")) && one.message.contains(text);
    }));
}

/// What stands on the screen of the links to the vehicle
QString warningOf(const EngineLinks &links, int id = kVehicle)
{
    return links.state()->vehicles().value(QString::number(id)).toMap().value(QStringLiteral("warning")).toString();
}
QVariantList waysOf(const EngineLinks &links, int id = kVehicle)
{
    return links.state()->vehicles().value(QString::number(id)).toMap().value(QStringLiteral("ways")).toList();
}
QVariantMap wayOf(const EngineLinks &links, const QString &name)
{
    for (const QVariant &way : waysOf(links)) {
        if (way.toMap().value(QStringLiteral("name")) == name) {
            return way.toMap();
        }
    }
    return {};
}
QString textOf(const EngineLinks &links, const QString &name) { return wayOf(links, name).value(QStringLiteral("text")).toString(); }

const QString kSeen = QStringLiteral("The vehicle is seen");
const QString kAnswers = QStringLiteral("The vehicle answers us");
const QString kDeaf = QStringLiteral("The vehicle does not hear us");
const QString kLost = QStringLiteral("The connection is lost");
const QString kDoesNotReach = QStringLiteral("The vehicle is seen, but commands do not reach it.");

void write(const SharedLinkConfigurationPtr &config, const mavlink_message_t &message)
{
    uint8_t data[MAVLINK_MAX_PACKET_LEN];
    const int size = mavlink_msg_to_send_buffer(data, &message);
    config->link()->writeBytesThreadSafe(reinterpret_cast<const char *>(data), size);
}

}  // namespace

void EngineLinkTest::init()
{
    UnitTest::init();
    MultiVehicleManager::instance()->init();
    // The small vehicle has no parameters and no plan, and what QGC says of that is not what is tested here
    for (const char *const category : {"ComponentInformation.CompInfoGeneral", "Vehicle.InitialConnectStateMachine", "Vehicle.Vehicle",
                                       "FactSystem.ParameterManager", "Vehicle.VehicleLinkManager", "Vehicle.MavCommandQueue", "Utilities.StateMachine",
                                       "Utilities.StateMachine.RetryableRequestMessageState", "Utilities.QGCStateMachine",
                                       "ComponentInformation.RequestMetaDataTypeStateMachine"}) {
        ignoreLogMessage(category, QtWarningMsg, QRegularExpression(QStringLiteral(".")));
    }
    ignoreLogMessage("API.QGCApplication.AppMessage", QtDebugMsg, QRegularExpression(QStringLiteral("showAppMessage")));
    ignoreLogMessage("DroneHub.EngineHost", QtInfoMsg, QRegularExpression(QStringLiteral("the engine")));
    ignoreLogMessage("default", QtInfoMsg, QRegularExpression(QStringLiteral(".")));
    // Here only the links are those of the engine: QGC asks for the parameters and the plan by itself
    ignoreLogMessage("DroneHub.EngineLink", QtWarningMsg, QRegularExpression(QStringLiteral("QGC itself has sent")));
    _ofApp = plugin()->engineLinks();
}

void EngineLinkTest::_engineOn()
{
    _host = std::make_unique<EngineHost>();
    _links = std::make_unique<EngineLinks>(*_host);
    plugin()->setEngineLinks(_links.get());
    QVERIFY(_host->start());
}

void EngineLinkTest::cleanup()
{
    LinkManager::instance()->disconnectAll();
    QTRY_VERIFY_WITH_TIMEOUT(LinkManager::instance()->links().isEmpty(), kWaitMsecs);
    QTRY_COMPARE_WITH_TIMEOUT(MultiVehicleManager::instance()->vehicles()->count(), 0, kWaitMsecs);
    QVERIFY(noVehicleIsLeft());
    settleEventLoopForCleanup();
    plugin()->setEngineLinks(_ofApp);
    if (_host) {
        _host->stop();
    }
    _links.reset();
    _host.reset();
    UnitTest::cleanup();
}

/// The test itself: a port for a link must not be one that the system gives to another socket before the link opens it (#346)
void EngineLinkTest::_aPortForLaterIsTakenByNobody()
{
    QSet<quint16> given;
    std::vector<std::unique_ptr<QUdpSocket>> others;
    for (int i = 0; i < 100; ++i) {
        const quint16 port = freePort();
        QVERIFY2(port != 0 && port < 32768, qPrintable(QString::number(port)));
        given.insert(port);
        others.push_back(std::make_unique<QUdpSocket>());
        QVERIFY(others.back()->bind(QHostAddress::AnyIPv4, 0));
    }
    QCOMPARE(given.size(), 100);
    for (const auto &other : others) {
        QVERIFY(!given.contains(other->localPort()));
    }
}

/// As it is for everybody who has not switched the engine on
void EngineLinkTest::_switchedOffQgcMakesTheLinks()
{
    SharedLinkConfigurationPtr config = udp(freePort());
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    QVERIFY(qobject_cast<UDPLink *>(config->link()));
    QVERIFY(!config->link()->isEngineLink());
    QVERIFY(plugin()->carriesVehicles(config->link()));
    QTRY_VERIFY_WITH_TIMEOUT(config->link()->isConnected(), kWaitMsecs);
}

void EngineLinkTest::_bothSeeTheVehicle()
{
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    QVERIFY(qobject_cast<EngineLink *>(config->link()));
    QTRY_VERIFY_WITH_TIMEOUT(config->link()->isConnected(), kWaitMsecs);

    const Drone drone(port);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    QCOMPARE(vehicleOf()->vehicleLinkManager()->primaryLink().lock().get(), config->link());
    std::atomic<int> seen = -1;
    QVERIFY(_host->post([&seen](EngineParts &parts) {
        const auto vehicle = parts.engine.vehicle(kVehicle);
        seen = vehicle && !vehicle->lost && vehicle->ways.size() == 1;
    }));
    QTRY_COMPARE_WITH_TIMEOUT(seen.load(), 1, kWaitMsecs);

    // What QGC sends arrives, and as it was: with the zeros at its end, which QGC cuts off
    vehicleOf()->sendMavCommand(MAV_COMP_ID_AUTOPILOT1, MAV_CMD_USER_1, false, 1.0f);
    QTRY_VERIFY_WITH_TIMEOUT(drone.commands(MAV_CMD_USER_1) > 0, kWaitMsecs);
}

void EngineLinkTest::_oneHeartbeatASecondAndNumbersWithoutAGap()
{
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    const Drone drone(port);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);

    const Clock::time_point from = Clock::now();
    QTest::qWait(6000);
    const int beats = countSince(drone.heard(MAVLINK_MSG_ID_HEARTBEAT), from);
    QVERIFY2(beats >= 5 && beats <= 7, qPrintable(QString::number(beats)));

    // QGC asks for its parameters meanwhile, and the engine for the clock
    const std::vector<Drone::Heard> all = drone.heard();
    QVERIFY(!drone.heard(MAVLINK_MSG_ID_TIMESYNC).empty());
    QVERIFY(all.size() > drone.heard(MAVLINK_MSG_ID_HEARTBEAT).size() + drone.heard(MAVLINK_MSG_ID_TIMESYNC).size());
    for (size_t i = 1; i < all.size(); ++i) {
        QCOMPARE(all[i].number, static_cast<uint8_t>(all[i - 1].number + 1));
        QCOMPARE(all[i].from, uint8_t(255));
    }
}

/// The engine has a thread of its own and would go on: the vehicle would think that somebody is flying it
void EngineLinkTest::_heartbeatEndsWhenTheScreenHangs()
{
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    const Drone drone(port);
    QTRY_VERIFY_WITH_TIMEOUT(drone.heard(MAVLINK_MSG_ID_HEARTBEAT).size() > 1, kWaitMsecs);

    const Clock::time_point hangs = Clock::now();
    QThread::sleep(8);
    const std::vector<Drone::Heard> beats = drone.heard(MAVLINK_MSG_ID_HEARTBEAT);
    QVERIFY(countSince(beats, hangs) >= 1);             // not at the first moment
    QCOMPARE(countSince(beats, hangs + 4s), 0);
    const Clock::time_point back = Clock::now();
    QTRY_VERIFY_WITH_TIMEOUT(countSince(drone.heard(MAVLINK_MSG_ID_HEARTBEAT), back) > 1, kWaitMsecs);
}

void EngineLinkTest::_noHeartbeatWhenItIsSwitchedOff()
{
    Fact *const setting = SettingsManager::instance()->mavlinkSettings()->sendGCSHeartbeat();
    setting->setRawValue(false);
    const auto again = qScopeGuard([setting]() { setting->setRawValue(true); });
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    const Drone drone(port);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    QTest::qWait(3000);
    QVERIFY(!drone.heard().empty());
    QVERIFY(drone.heard(MAVLINK_MSG_ID_HEARTBEAT).empty());
    setting->setRawValue(true);
    QTRY_VERIFY_WITH_TIMEOUT(!drone.heard(MAVLINK_MSG_ID_HEARTBEAT).empty(), kWaitMsecs);
}

/// On the only way too: a vehicle that does not hear us still shows where it flies, and one that is gone does not
void EngineLinkTest::_deafIsNotLost()
{
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    Drone drone(port);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);

    enum Is { Nothing, Fine, Deaf, Lost, Both };
    const auto is = [this]() {
        std::atomic<int> result = Nothing;
        if (!_host->post([&result](EngineParts &parts) {
            const auto vehicle = parts.engine.vehicle(kVehicle);
            result = !vehicle ? Both : vehicle->lost ? (vehicle->deaf ? Both : Lost) : (vehicle->deaf ? Deaf : Fine);
        })) {
            return int(Nothing);
        }
        while (result == Nothing) {
            QThread::msleep(1);
        }
        return result.load();
    };
    QTest::qWait(5000);                                 // longer than it takes to call a way deaf
    QCOMPARE(is(), int(Fine));

    drone.hears(false);
    QTRY_COMPARE_WITH_TIMEOUT(is(), int(Deaf), kWaitMsecs);
    QTest::qWait(3000);
    QCOMPARE(is(), int(Deaf));
    QVERIFY(!vehicleOf()->vehicleLinkManager()->communicationLost());

    drone.hears(true);
    QTRY_COMPARE_WITH_TIMEOUT(is(), int(Fine), kWaitMsecs);

    drone.speakOn(0);
    drone.hears(false);
    QTRY_COMPARE_WITH_TIMEOUT(is(), int(Lost), kWaitMsecs);
    QTest::qWait(3000);
    QCOMPARE(is(), int(Lost));
}

/// UDPLink of QGC writes everything to each address (#155)
void EngineLinkTest::_twoAddressesNoCommandTwice()
{
    ignoreLogMessage("DroneHub.EngineLink", QtWarningMsg, QRegularExpression(QStringLiteral("was not sent")));
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    Drone drone(port, 2);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    QTest::qWait(1000);
    const auto send = [&config](uint16_t command) {
        mavlink_message_t message;
        (void) mavlink_msg_command_long_pack(255, MAV_COMP_ID_MISSIONPLANNER, &message, kVehicle, MAV_COMP_ID_AUTOPILOT1, command,
                                             0, 0, 0, 0, 0, 0, 0, 0);
        uint8_t data[MAVLINK_MAX_PACKET_LEN];
        const int size = mavlink_msg_to_send_buffer(data, &message);
        config->link()->writeBytesThreadSafe(reinterpret_cast<const char *>(data), size);
    };
    send(MAV_CMD_USER_1);
    QTest::qWait(1000);
    QVERIFY2(drone.commands(MAV_CMD_USER_1) <= 1, qPrintable(QString::number(drone.commands(MAV_CMD_USER_1))));

    // One of them falls silent: it is certain again where the vehicle is
    drone.speakOn(1);
    QTest::qWait(8000);
    send(MAV_CMD_USER_2);
    QTRY_COMPARE_WITH_TIMEOUT(drone.commands(MAV_CMD_USER_2), 1, kWaitMsecs);
    QTest::qWait(500);
    QCOMPARE(drone.commands(MAV_CMD_USER_2), 1);
}

void EngineLinkTest::_notForTheEngineYet_data()
{
    QTest::addColumn<QString>("kind");
    for (const char *const kind : {"bluetooth", "high latency", "parity", "flow control", "stop bits", "data bits", "DTR"}) {
        QTest::newRow(kind) << QString::fromLatin1(kind);
    }
}

/// Not the old way without a word: it is not opened, and the user reads why
void EngineLinkTest::_notForTheEngineYet()
{
    QFETCH(QString, kind);
    _engineOn();
    LinkConfiguration *made = nullptr;
    if (kind == QStringLiteral("bluetooth")) {
        made = new BluetoothConfiguration(kind);
    } else if (kind == QStringLiteral("high latency")) {
        made = new UDPConfiguration(kind);
        made->setHighLatency(true);
    } else {
        auto *const serial = new SerialConfiguration(kind);
        serial->setPortName(QStringLiteral("/dev/none"));
        if (kind == QStringLiteral("parity")) {
            serial->setParity(QSerialPort::EvenParity);
        } else if (kind == QStringLiteral("flow control")) {
            serial->setFlowControl(QSerialPort::HardwareControl);
        } else if (kind == QStringLiteral("stop bits")) {
            serial->setStopBits(QSerialPort::TwoStop);
        } else if (kind == QStringLiteral("data bits")) {
            serial->setDataBits(QSerialPort::Data7);
        } else {
            serial->setdtrForceLow(true);
        }
        made = serial;
    }
    made->setDynamic(true);
    SharedLinkConfigurationPtr config = LinkManager::instance()->addConfiguration(made);
    expectLogMessage("DroneHub.EngineLinks", QtWarningMsg, QRegularExpression(QStringLiteral("%1.* is not opened").arg(kind)));
    QVERIFY(!LinkManager::instance()->createConnectedLink(config));
    verifyExpectedLogMessage();
    QVERIFY(!config->link());
    QVERIFY(!config->linkActive());
    QVERIFY(LinkManager::instance()->links().isEmpty());
}

/// The firmware update opens the same port right after it
void EngineLinkTest::_disconnectFreesThePort()
{
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    QTRY_VERIFY_WITH_TIMEOUT(config->link()->isConnected(), kWaitMsecs);
    const auto bind = [port]() {
        QUdpSocket socket;
        return socket.bind(QHostAddress::AnyIPv4, port, QUdpSocket::DontShareAddress);
    };
    QVERIFY(!bind());
    int free = -1;
    // Held: otherwise it is deleted in the first slot, that of LinkManager, and this one is not called any more
    SharedLinkInterfacePtr held = LinkManager::instance()->sharedLinkInterfacePointerForLink(config->link());
    (void) connect(held.get(), &LinkInterface::disconnected, this, [&free, bind]() { free = bind(); });
    config->link()->disconnect();
    config->link()->disconnect();                       // two may do it
    QCOMPARE(free, -1);
    QTRY_COMPARE_WITH_TIMEOUT(free, 1, kWaitMsecs);
    QTRY_VERIFY_WITH_TIMEOUT(!config->link(), kWaitMsecs);
}

/// cleanup() of the app stops the engine, and vehicles may go only after that
void EngineLinkTest::_endsWithTheEngineStopped()
{
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    SharedLinkConfigurationPtr other = udp(freePort(), QStringLiteral("another one"));
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    QVERIFY(LinkManager::instance()->createConnectedLink(other));
    const Drone drone(port);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    other->link()->disconnect();
    _host->stop();
    QTRY_VERIFY_WITH_TIMEOUT(!other->link(), kWaitMsecs);
    QVERIFY(config->link());
    config->link()->disconnect();
    QTRY_VERIFY_WITH_TIMEOUT(!config->link(), kWaitMsecs);
    QTRY_VERIFY_WITH_TIMEOUT(!vehicleOf(), kWaitMsecs);
}

/// Only the engine opens it again. For QGC it is the same link and the same vehicle
void EngineLinkTest::_tcpBreaksAndComesBack()
{
    ignoreLogMessage("DroneHub.EngineLink", QtWarningMsg, QRegularExpression(QStringLiteral(".")));
    _engineOn();
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    SharedLinkConfigurationPtr config = tcp(server.serverPort());
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    QSignalSpy errors(config->link(), &LinkInterface::communicationError);
    QSignalSpy ended(config->link(), &LinkInterface::disconnected);
    const auto beat = [](QTcpSocket &socket) {
        mavlink_message_t message;
        (void) mavlink_msg_heartbeat_pack(kVehicle, MAV_COMP_ID_AUTOPILOT1, &message, MAV_TYPE_QUADROTOR, MAV_AUTOPILOT_PX4,
                                          MAV_MODE_FLAG_CUSTOM_MODE_ENABLED, 0, MAV_STATE_STANDBY);
        uint8_t data[MAVLINK_MAX_PACKET_LEN];
        const qint64 size = mavlink_msg_to_send_buffer(data, &message);
        return socket.write(reinterpret_cast<const char *>(data), size) == size;
    };
    QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), kWaitMsecs);
    std::unique_ptr<QTcpSocket> first(server.nextPendingConnection());
    QVERIFY(beat(*first));
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    const Vehicle *const vehicle = vehicleOf();
    first->abort();
    first.reset();

    QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), kWaitMsecs);
    std::unique_ptr<QTcpSocket> second(server.nextPendingConnection());
    QSignalSpy bytes(config->link(), &LinkInterface::bytesReceived);
    QVERIFY(beat(*second));
    QTRY_VERIFY_WITH_TIMEOUT(!bytes.isEmpty(), kWaitMsecs);
    QCOMPARE(vehicleOf(), vehicle);
    QCOMPARE(errors.count(), 1);
    QCOMPARE(ended.count(), 0);
}

/// The user has pressed Connect and sees that it did not work, as with TCPLink
void EngineLinkTest::_tcpThatIsNotThereEnds()
{
    _engineOn();
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    const quint16 port = server.serverPort();
    server.close();
    SharedLinkConfigurationPtr config = tcp(port);
    expectLogMessage("DroneHub.EngineLink", QtWarningMsg, QRegularExpression(QStringLiteral("tcp of the test")));
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    QSignalSpy errors(config->link(), &LinkInterface::communicationError);
    QTRY_VERIFY_WITH_TIMEOUT(!config->link(), kWaitMsecs);
    verifyExpectedLogMessage();
    QCOMPARE(errors.count(), 1);
}

void EngineLinkTest::_hostWithPort0IsSaidOnce()
{
    _engineOn();
    auto *const made = new UDPConfiguration(QStringLiteral("udp of the test"));
    made->setDynamic(true);
    made->setLocalPort(freePort());
    made->addHost(QStringLiteral("127.0.0.1"), 0);
    SharedLinkConfigurationPtr config = LinkManager::instance()->addConfiguration(made);
    expectLogMessage("DroneHub.EngineLink", QtWarningMsg, QRegularExpression(QStringLiteral("127\\.0\\.0\\.1 needs a port")));
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    QSignalSpy errors(config->link(), &LinkInterface::communicationError);
    QTest::qWait(3500);                                 // the engine tries every second
    QCOMPARE(errors.count(), 1);
    verifyExpectedLogMessage();
    QVERIFY(!config->link()->isConnected());
}

/// Bytes that come back from there are not read: a Vehicle would take it for a way, and write to it past the engine
void EngineLinkTest::_forwardingIsNoWayToAVehicle()
{
    _engineOn();
    const quint16 port = freePort();
    auto *const made = new UDPConfiguration(QStringLiteral("forwarding of the test"));
    made->setDynamic(true);
    made->setForwarding(true);
    made->setLocalPort(port);
    SharedLinkConfigurationPtr config = LinkManager::instance()->addConfiguration(made);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    QVERIFY(qobject_cast<UDPLink *>(config->link()));
    QVERIFY(!plugin()->carriesVehicles(config->link()));
    QSignalSpy bytes(config->link(), &LinkInterface::bytesReceived);
    const Drone drone(port);
    QTRY_VERIFY_WITH_TIMEOUT(bytes.count() >= 5, kWaitMsecs);
    QVERIFY(!vehicleOf());
}

void EngineLinkTest::_signedMessagesAreSaid()
{
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    expectLogMessage("DroneHub.EngineLinks", QtWarningMsg, QRegularExpression(QStringLiteral("vehicle 7 signs its messages")));
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    const Drone drone(port, 1, 7, true);
    QTest::qWait(2000);
    verifyExpectedLogMessage();                         // once: a second one would be one too many
}

void EngineLinkTest::_signingCannotBeSwitchedOn()
{
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    const Drone drone(port);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    auto *const signing = vehicleOf()->findChild<VehicleSigningController *>();
    QVERIFY(signing);
    QSignalSpy failed(signing, &VehicleSigningController::signingFailed);
    signing->enable(QStringLiteral("a key"));
    signing->disable();
    QCOMPARE(failed.count(), 2);
    QTest::qWait(500);
    QVERIFY(drone.heard(MAVLINK_MSG_ID_SETUP_SIGNING).empty());
}

void EngineLinkTest::_changedSystemIdNeedsARestart()
{
    Fact *const id = SettingsManager::instance()->mavlinkSettings()->gcsMavlinkSystemID();
    const auto again = qScopeGuard([id]() { id->setRawValue(255); });
    _engineOn();
    LogManager::clearCapturedMessages();
    id->setRawValue(254);
    const auto messages = LogManager::capturedMessages();
    QVERIFY(std::any_of(messages.begin(), messages.end(),
                        [](const LogEntry &one) { return one.message.contains(QStringLiteral("only after a restart")); }));
}

void EngineLinkTest::_errorIsSaidAndNothingGoesTheOldWay()
{
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    const Drone drone(port);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    expectLogMessage("DroneHub.EngineHost", QtCriticalMsg, QRegularExpression(QStringLiteral("broken on purpose")));
    QVERIFY(_host->post([](EngineParts &) { throw std::runtime_error("broken on purpose"); }));
    QTRY_COMPARE_WITH_TIMEOUT(_host->state(), EngineHost::State::Failed, kWaitMsecs);
    verifyExpectedLogMessage();
    QTest::qWait(500);
    const size_t before = drone.heard().size();
    QTest::qWait(2000);
    QCOMPARE(drone.heard().size(), before);

    // A new one is none of QGC either
    expectLogMessage("DroneHub.EngineLink", QtWarningMsg, QRegularExpression(QStringLiteral("another one.*not running")));
    SharedLinkConfigurationPtr other = udp(freePort(), QStringLiteral("another one"));
    QVERIFY(LinkManager::instance()->createConnectedLink(other));
    QVERIFY(qobject_cast<EngineLink *>(other->link()));
    QTest::qWait(200);
    verifyExpectedLogMessage();
    QVERIFY(!other->link()->isConnected());
}

/// The pilot thinks that the motors stop, and nothing has left the computer
void EngineLinkTest::_commandThatIsNotSentIsSaid()
{
    ignoreLogMessage("DroneHub.EngineLink", QtWarningMsg, QRegularExpression(QStringLiteral("was not sent")));
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    Drone drone(port, 2);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    QTRY_VERIFY_WITH_TIMEOUT(isInDoubt(*_host, true), kWaitMsecs);
    LogManager::clearCapturedMessages();
    vehicleOf()->emergencyStop();
    QTRY_COMPARE_WITH_TIMEOUT(timesRead(QStringLiteral("NOT SENT to vehicle %1: Emergency stop. Two vehicles have this number").arg(kVehicle)),
                              1, 1000);
    QCOMPARE(drone.commands(MAV_CMD_COMPONENT_ARM_DISARM), 0);

    // Other words for another command, and a mode, which is no command here
    vehicleOf()->sendMavCommand(MAV_COMP_ID_AUTOPILOT1, MAV_CMD_NAV_RETURN_TO_LAUNCH, false);
    QTRY_COMPARE_WITH_TIMEOUT(timesRead(QStringLiteral("NOT SENT")), 2, 1000);
    mavlink_message_t mode;
    (void) mavlink_msg_set_mode_pack(255, MAV_COMP_ID_MISSIONPLANNER, &mode, kVehicle, MAV_MODE_FLAG_CUSTOM_MODE_ENABLED, 4);
    write(config, mode);
    QTRY_COMPARE_WITH_TIMEOUT(timesRead(QStringLiteral("Flight mode")), 1, 1000);

    // QGC repeats what is not answered: the same text again and again would hide what is new
    QTest::qWait(4000);
    QCOMPARE(timesRead(QStringLiteral("Emergency stop")), 1);

    // It is certain again where the vehicle is: the command goes out, and nobody is told that it does not
    drone.speakOn(1);
    QTest::qWait(8000);
    LogManager::clearCapturedMessages();
    vehicleOf()->emergencyStop();
    QTRY_VERIFY_WITH_TIMEOUT(drone.commands(MAV_CMD_COMPONENT_ARM_DISARM) > 0, kWaitMsecs);
    QCOMPARE(timesRead(QStringLiteral("NOT SENT")), 0);
}

/// The sticks come 25 times a second: one text for all of them, and one more when the reason is another
void EngineLinkTest::_streamThatIsNotSentIsSaidOnce()
{
    ignoreLogMessage("DroneHub.EngineLink", QtWarningMsg, QRegularExpression(QStringLiteral("was not sent")));
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    Drone drone(port, 2);
    drone.speakOn(1);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    const auto moveSticks = [&config](int times) {
        for (int i = 0; i < times; ++i) {
            mavlink_message_t sticks;
            (void) mavlink_msg_manual_control_pack(255, MAV_COMP_ID_MISSIONPLANNER, &sticks, kVehicle, 0, 0, 500, 0, 0, 0, 0, 0, 0,
                                                   0, 0, 0, 0, 0, 0);
            write(config, sticks);
            QTest::qWait(40);
        }
    };
    const QString two = QStringLiteral("Nothing is sent to vehicle %1 now. It is heard at two addresses").arg(kVehicle);
    const QString same = QStringLiteral("Nothing is sent to vehicle %1 now. Two vehicles have this number").arg(kVehicle);

    // Silent at the first address, so it is not said that two vehicles are there; that takes heartbeats from both
    LogManager::clearCapturedMessages();
    drone.moveTo(1);
    QTRY_VERIFY_WITH_TIMEOUT(isInDoubt(*_host, false), kWaitMsecs);
    moveSticks(25);
    QCOMPARE(timesRead(two), 1);
    QCOMPARE(timesRead(same), 0);

    drone.speakOn(2);
    QTRY_VERIFY_WITH_TIMEOUT(isInDoubt(*_host, true), kWaitMsecs);
    moveSticks(25);
    QCOMPARE(timesRead(two), 1);
    QCOMPARE(timesRead(same), 1);
    QVERIFY(drone.heard(MAVLINK_MSG_ID_MANUAL_CONTROL).empty());
}

void EngineLinkTest::_afterAnErrorTheEmergencyStopSaysThatItIsNotSent()
{
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    const Drone drone(port);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    ignoreLogMessage("DroneHub.EngineHost", QtCriticalMsg, QRegularExpression(QStringLiteral("broken on purpose")));
    QVERIFY(_host->post([](EngineParts &) { throw std::runtime_error("broken on purpose"); }));
    QTRY_COMPARE_WITH_TIMEOUT(_host->state(), EngineHost::State::Failed, kWaitMsecs);
    LogManager::clearCapturedMessages();
    vehicleOf()->emergencyStop();
    QTRY_COMPARE_WITH_TIMEOUT(timesRead(QStringLiteral("NOT SENT to vehicle %1: Emergency stop. The engine has stopped").arg(kVehicle)),
                              1, 1000);
    QTest::qWait(500);
    QCOMPARE(drone.commands(MAV_CMD_COMPONENT_ARM_DISARM), 0);
}

/// Each one that QGC could send, by its own table: were one of them not known to the engine, it would never leave the computer
void EngineLinkTest::_everyMessageOfTheAppIsKnown()
{
    static constexpr mavlink_msg_entry_t kAll[] = MAVLINK_MESSAGE_CRCS;
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    const Drone drone(port);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    QSet<uint32_t> wanted;
    for (const mavlink_msg_entry_t &entry : kAll) {
        mavlink_message_t message {};
        message.msgid = entry.msgid;
        (void) mavlink_finalize_message(&message, 255, MAV_COMP_ID_MISSIONPLANNER, entry.min_msg_len, entry.max_msg_len, entry.crc_extra);
        write(config, message);
        wanted.insert(entry.msgid);
        QTest::qWait(2);
    }
    QVERIFY(wanted.size() > 300);
    const auto missing = [&drone, &wanted]() {
        QSet<uint32_t> left = wanted;
        for (const Drone::Heard &one : drone.heard()) {
            (void) left.remove(one.message);
        }
        return left;
    };
    QTRY_COMPARE_WITH_TIMEOUT(missing(), QSet<uint32_t>(), kWaitMsecs);
}

/// Should a later QGC send one that the engine does not know
void EngineLinkTest::_unknownMessageIsSaid()
{
    ignoreLogMessage("DroneHub.EngineLink", QtWarningMsg, QRegularExpression(QStringLiteral("was not sent")));
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    const Drone drone(port);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    LogManager::clearCapturedMessages();
    mavlink_message_t message {};
    message.msgid = 0xFFFFF0;
    (void) mavlink_finalize_message(&message, 255, MAV_COMP_ID_MISSIONPLANNER, 4, 4, 0);
    write(config, message);
    write(config, message);
    QTRY_COMPARE_WITH_TIMEOUT(timesRead(QStringLiteral("message 16777200 was not sent. The engine does not know it")), 1, 1000);
}

/// Two that write one parameter or arm one vehicle: on the link nobody sees it, for the engine numbers both
void EngineLinkTest::_whatOnlyTheEngineMaySendIsNoticed()
{
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    const Drone drone(port);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    const auto noticed = [this](const char *what) { return _links->besideEngine().contains(QLatin1String(what)); };
    const auto order = [&config](uint16_t command, float param1, float param2) {
        mavlink_message_t message {};
        (void) mavlink_msg_command_long_pack(255, MAV_COMP_ID_MISSIONPLANNER, &message, kVehicle, MAV_COMP_ID_AUTOPILOT1, command, 0, param1, param2, 0, 0, 0, 0, 0);
        write(config, message);
    };
    const auto fly = [&config](uint8_t current) {
        mavlink_message_t message {};
        (void) mavlink_msg_mission_item_int_pack(255, MAV_COMP_ID_MISSIONPLANNER, &message, kVehicle, MAV_COMP_ID_AUTOPILOT1, 0, MAV_FRAME_GLOBAL_RELATIVE_ALT_INT,
                                                 MAV_CMD_NAV_WAYPOINT, current, 1, 0, 0, 0, 0, 0, 0, 10, MAV_MISSION_TYPE_MISSION);
        write(config, message);
    };

    order(MAV_CMD_COMPONENT_ARM_DISARM, 0, 21196);      // the emergency stop goes past the engine on purpose
    fly(2);                                             // to fly there now is no part of a plan
    order(MAV_CMD_USER_1, 0, 0);
    QTRY_VERIFY_WITH_TIMEOUT(drone.commands(MAV_CMD_USER_1) > 0, kWaitMsecs);
    QTest::qWait(100);
    QVERIFY(!noticed("MAV_CMD_COMPONENT_ARM_DISARM"));
    QVERIFY(!noticed("MISSION_ITEM_INT"));
    QVERIFY(!noticed("PARAM_SET"));

    order(MAV_CMD_COMPONENT_ARM_DISARM, 1, 0);
    order(MAV_CMD_DO_SET_MODE, 1, 4);
    fly(0);
    mavlink_message_t message {};
    (void) mavlink_msg_param_set_pack(255, MAV_COMP_ID_MISSIONPLANNER, &message, kVehicle, MAV_COMP_ID_AUTOPILOT1, "A", 1, MAV_PARAM_TYPE_REAL32);
    write(config, message);
    write(config, message);
    for (const char *const what : {"MAV_CMD_COMPONENT_ARM_DISARM", "MAV_CMD_DO_SET_MODE", "MISSION_ITEM_INT", "PARAM_SET"}) {
        QTRY_VERIFY2_WITH_TIMEOUT(noticed(what), what, kWaitMsecs);
        QCOMPARE(_links->besideEngine().count(QLatin1String(what)), 1);
    }
}

/// It is on, only not yet there: a link of QGC would go past it for as long as the app runs
void EngineLinkTest::_openedBeforeTheStartIsNoLinkOfQgc()
{
    ignoreLogMessage("DroneHub.EngineLink", QtWarningMsg, QRegularExpression(QStringLiteral("not running")));
    const QString key = QString::fromLatin1(EngineHost::kSetting);
    const QVariant before = QSettings().value(key);
    const auto restore = qScopeGuard([&key, &before]() {
        before.isValid() ? QSettings().setValue(key, before) : QSettings().remove(key);
    });
    QSettings().setValue(key, true);
    _host = std::make_unique<EngineHost>();
    _links = std::make_unique<EngineLinks>(*_host);
    plugin()->setEngineLinks(_links.get());
    SharedLinkConfigurationPtr config = udp(freePort());
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    QVERIFY(qobject_cast<EngineLink *>(config->link()));
    UDPConfiguration ofQgc(QStringLiteral("made past the engine"));
    SharedLinkConfigurationPtr shared = std::make_shared<UDPConfiguration>(&ofQgc);
    const UDPLink old(shared);
    QVERIFY(!plugin()->carriesVehicles(&old));

    // Whoever switches it on while the app runs changes nothing before the next start, and in a flight least of all
    _links = std::make_unique<EngineLinks>(*_host);
    plugin()->setEngineLinks(_links.get());
    QSettings().setValue(key, false);
    QVERIFY(!plugin()->carriesVehicles(&old));
}

/// Said once when it goes and once when it is back, and it stays the same vehicle
void EngineLinkTest::_tcpIsLostOnceAndBackOnce()
{
    ignoreLogMessage("DroneHub.EngineLink", QtWarningMsg, QRegularExpression(QStringLiteral(".")));
    _engineOn();
    auto server = std::make_unique<QTcpServer>();
    QVERIFY(server->listen(QHostAddress::LocalHost));
    const quint16 port = server->serverPort();
    SharedLinkConfigurationPtr config = tcp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));

    std::unique_ptr<QTcpSocket> socket;
    QTimer beat;
    (void) connect(&beat, &QTimer::timeout, this, [&]() {
        if (!socket) {
            return;
        }
        mavlink_message_t message;
        (void) mavlink_msg_heartbeat_pack(kVehicle, MAV_COMP_ID_AUTOPILOT1, &message, MAV_TYPE_QUADROTOR, MAV_AUTOPILOT_PX4,
                                          MAV_MODE_FLAG_CUSTOM_MODE_ENABLED, 0, MAV_STATE_STANDBY);
        uint8_t data[MAVLINK_MAX_PACKET_LEN];
        const qint64 size = mavlink_msg_to_send_buffer(data, &message);
        (void) socket->write(reinterpret_cast<const char *>(data), size);
    });
    beat.start(200);
    QTRY_VERIFY_WITH_TIMEOUT(server->hasPendingConnections(), kWaitMsecs);
    socket.reset(server->nextPendingConnection());
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    Vehicle *const vehicle = vehicleOf();
    QSignalSpy lost(vehicle->vehicleLinkManager(), &VehicleLinkManager::communicationLostChanged);
    QTRY_COMPARE_WITH_TIMEOUT(textOf(*_links, config->name()), kSeen, kWaitMsecs);
    QTest::qWait(1000);
    QCOMPARE(lost.count(), 0);

    server->close();
    socket->abort();
    socket.reset();
    QTRY_COMPARE_WITH_TIMEOUT(lost.count(), 1, kWaitMsecs);
    QVERIFY(vehicle->vehicleLinkManager()->communicationLost());
    QTRY_VERIFY_WITH_TIMEOUT(textOf(*_links, config->name()).startsWith(kLost + QStringLiteral(": ")), kWaitMsecs);     // with the reason
    QTest::qWait(3000);
    QCOMPARE(vehicleOf(), vehicle);

    server = std::make_unique<QTcpServer>();
    QVERIFY(server->listen(QHostAddress::LocalHost, port));
    QTRY_VERIFY_WITH_TIMEOUT(server->hasPendingConnections(), kWaitMsecs);
    socket.reset(server->nextPendingConnection());
    QTRY_COMPARE_WITH_TIMEOUT(lost.count(), 2, kWaitMsecs);
    QVERIFY(!vehicle->vehicleLinkManager()->communicationLost());
    QTest::qWait(3000);
    QCOMPARE(lost.count(), 2);
    QCOMPARE(vehicleOf(), vehicle);
    QCOMPARE(textOf(*_links, config->name()), kSeen);           // it never answers
    beat.stop();
}

/// The end of the warning is no good news: the only way is deaf, one answer comes, and then none any more
void EngineLinkTest::_seenIsNotCalledGood()
{
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    Drone drone(port);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    QTRY_COMPARE_WITH_TIMEOUT(textOf(*_links, config->name()), kAnswers, kWaitMsecs);
    QSignalSpy lost(vehicleOf()->vehicleLinkManager(), &VehicleLinkManager::communicationLostChanged);

    drone.hears(false);
    QTRY_COMPARE_WITH_TIMEOUT(warningOf(*_links), kDoesNotReach, kWaitMsecs);
    QCOMPARE(_links->state()->warnings(), QStringList(kDoesNotReach));
    QCOMPARE(textOf(*_links, config->name()), kDeaf);

    LogManager::clearCapturedMessages();
    const auto oneAnswer = [&]() {
        drone.hearsOnce();
        QElapsedTimer since;
        since.start();
        bool gone = false;
        qint64 answered = 0;
        while (since.elapsed() < 20000) {
            QTest::qWait(50);
            const QString text = textOf(*_links, config->name());
            if (!warningOf(*_links).isEmpty()) {
                if (gone) {
                    break;                                      // and it is said again
                }
                continue;
            }
            if (!gone) {
                gone = true;
                answered = since.elapsed();
            }
            // Nothing better than that, and that it answers only as long as the answer is new
            if (text != kSeen && !(text == kAnswers && since.elapsed() - answered < 4500)) {
                return QStringLiteral("%1 after %2 ms").arg(text).arg(since.elapsed() - answered);
            }
        }
        return !gone ? QStringLiteral("the warning stayed") : warningOf(*_links) == kDoesNotReach ? QString() : QStringLiteral("no warning again");
    };
    QCOMPARE(oneAnswer(), QString());
    QCOMPARE(lost.count(), 0);                                  // so nobody has said "regained"
    QCOMPARE(timesRead(QStringLiteral("regained")), 0);

    // The same after it was gone
    drone.speakOn(0);
    QTRY_COMPARE_WITH_TIMEOUT(lost.count(), 1, kWaitMsecs);
    QCOMPARE(warningOf(*_links), QString());
    QTRY_COMPARE_WITH_TIMEOUT(textOf(*_links, config->name()), kLost, kWaitMsecs);
    drone.speakOn(1);
    QTRY_COMPARE_WITH_TIMEOUT(lost.count(), 2, kWaitMsecs);     // it is heard again, no more
    // Seen, until the engine has found that it still does not hear us: that takes a second or two, and on a slow computer it is
    // found before anybody has looked here. What must never stand there is that it answers
    QString shown;
    QTRY_VERIFY_WITH_TIMEOUT((shown = textOf(*_links, config->name())) == kSeen || shown == kDeaf, kWaitMsecs);
    QTRY_COMPARE_WITH_TIMEOUT(warningOf(*_links), kDoesNotReach, 2 * kWaitMsecs);
    QCOMPARE(textOf(*_links, config->name()), kDeaf);
    QCOMPARE(oneAnswer(), QString());
    QCOMPARE(lost.count(), 2);
}

/// Only the autopilot counts: with a camera that goes on talking the vehicle is lost all the same
void EngineLinkTest::_cameraIsNoVehicle()
{
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    Drone drone(port);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    const VehicleLinkManager *const manager = vehicleOf()->vehicleLinkManager();
    QTest::qWait(3000);
    QVERIFY(!manager->communicationLost());
    drone.onlyCamera(true);
    QTRY_VERIFY_WITH_TIMEOUT(manager->communicationLost(), kWaitMsecs);
    QTest::qWait(2000);
    QVERIFY(manager->communicationLost());
    drone.onlyCamera(false);
    QTRY_VERIFY_WITH_TIMEOUT(!manager->communicationLost(), kWaitMsecs);
}

/// One of two links falls silent: which one is used now is said, and the old one stays in the list
void EngineLinkTest::_switchedLinkIsSaidAndTheOldOneStaysInTheList()
{
    _engineOn();
    const quint16 portA = freePort();
    const quint16 portB = freePort();
    SharedLinkConfigurationPtr a = udp(portA, QStringLiteral("radio"));
    SharedLinkConfigurationPtr b = udp(portB, QStringLiteral("wifi"));
    QVERIFY(LinkManager::instance()->createConnectedLink(a));
    QVERIFY(LinkManager::instance()->createConnectedLink(b));
    Drone first(portA);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    const Drone second(portB);
    QTRY_COMPARE_WITH_TIMEOUT(waysOf(*_links).size(), 2, kWaitMsecs);
    QTRY_COMPARE_WITH_TIMEOUT(textOf(*_links, b->name()), kAnswers, kWaitMsecs);
    VehicleLinkManager *const manager = vehicleOf()->vehicleLinkManager();
    QVERIFY(wayOf(*_links, a->name()).value(QStringLiteral("main")).toBool());
    QVERIFY(!wayOf(*_links, b->name()).value(QStringLiteral("main")).toBool());
    QCOMPARE(manager->primaryLinkName(), a->name());
    QCOMPARE(warningOf(*_links), QString());
    QSignalSpy lost(manager, &VehicleLinkManager::communicationLostChanged);

    LogManager::clearCapturedMessages();
    first.speakOn(0);
    QTRY_COMPARE_WITH_TIMEOUT(manager->primaryLinkName(), b->name(), kWaitMsecs);
    QTRY_COMPARE_WITH_TIMEOUT(timesRead(QStringLiteral("Communication switched: wifi")), 1, kWaitMsecs);
    QTest::qWait(15000);                                        // the engine forgets an address after 10 s
    QCOMPARE(waysOf(*_links).size(), 2);
    QCOMPARE(textOf(*_links, a->name()), kLost);
    QVERIFY(wayOf(*_links, b->name()).value(QStringLiteral("main")).toBool());
    QCOMPARE(timesRead(QStringLiteral("switched")), 1);
    QCOMPARE(timesRead(QStringLiteral("Switching")), 0);        // QGC says nothing beside it
    QCOMPARE(lost.count(), 0);
}

/// To a link where the vehicle is heard, and to no other
void EngineLinkTest::_wayIsChosenByHand()
{
    _engineOn();
    const quint16 portA = freePort();
    const quint16 portB = freePort();
    SharedLinkConfigurationPtr a = udp(portA, QStringLiteral("radio"));
    SharedLinkConfigurationPtr b = udp(portB, QStringLiteral("wifi"));
    QVERIFY(LinkManager::instance()->createConnectedLink(a));
    QVERIFY(LinkManager::instance()->createConnectedLink(b));
    Drone first(portA);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    const Drone second(portB);
    QTRY_COMPARE_WITH_TIMEOUT(textOf(*_links, b->name()), kAnswers, kWaitMsecs);
    VehicleLinkManager *const manager = vehicleOf()->vehicleLinkManager();
    QCOMPARE(manager->primaryLinkName(), a->name());

    LogManager::clearCapturedMessages();
    manager->setPrimaryLinkByName(b->name());
    QTRY_COMPARE_WITH_TIMEOUT(manager->primaryLinkName(), b->name(), kWaitMsecs);
    QTRY_COMPARE_WITH_TIMEOUT(timesRead(QStringLiteral("Communication switched: wifi")), 1, kWaitMsecs);
    vehicleOf()->sendMavCommand(MAV_COMP_ID_AUTOPILOT1, MAV_CMD_USER_3, false, 1.0f);
    QTRY_VERIFY_WITH_TIMEOUT(second.commands(MAV_CMD_USER_3) > 0, kWaitMsecs);
    QCOMPARE(first.commands(MAV_CMD_USER_3), 0);

    first.speakOn(0);
    QTRY_COMPARE_WITH_TIMEOUT(textOf(*_links, a->name()), kLost, kWaitMsecs);
    manager->setPrimaryLinkByName(a->name());
    QTRY_COMPARE_WITH_TIMEOUT(timesRead(QStringLiteral("The link was not changed to radio")), 1, kWaitMsecs);
    QTest::qWait(1500);
    QCOMPARE(manager->primaryLinkName(), b->name());
}

void EngineLinkTest::_twoAddressesAreSaid()
{
    ignoreLogMessage("DroneHub.EngineLink", QtWarningMsg, QRegularExpression(QStringLiteral("was not sent")));
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    Drone drone(port, 2);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    QTRY_VERIFY_WITH_TIMEOUT(!warningOf(*_links).isEmpty(), kWaitMsecs);
    QVERIFY(isInDoubt(*_host, false) || isInDoubt(*_host, true));
    const QString text = warningOf(*_links);
    QVERIFY2(text.contains(QStringLiteral("two addresses")) || text.contains(QStringLiteral("same number (1)")), qPrintable(text));
    QCOMPARE(waysOf(*_links).size(), 1);                        // it is one link
    drone.speakOn(1);
    QTRY_COMPARE_WITH_TIMEOUT(warningOf(*_links), QString(), 2 * kWaitMsecs);
}

void EngineLinkTest::_twoVehiclesOfOneNumberAreSaid()
{
    ignoreLogMessage("DroneHub.EngineLink", QtWarningMsg, QRegularExpression(QStringLiteral("was not sent")));
    _engineOn();
    const quint16 portA = freePort();
    const quint16 portB = freePort();
    SharedLinkConfigurationPtr a = udp(portA, QStringLiteral("radio"));
    SharedLinkConfigurationPtr b = udp(portB, QStringLiteral("wifi"));
    QVERIFY(LinkManager::instance()->createConnectedLink(a));
    QVERIFY(LinkManager::instance()->createConnectedLink(b));
    const Drone first(portA);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    Drone second(portB, 1, kVehicle);
    second.clockIsAhead(1h);
    QTRY_COMPARE_WITH_TIMEOUT(warningOf(*_links),
                              QStringLiteral("Two vehicles have the same number (1). Commands are sent to neither. Disconnect one of them."), 2 * kWaitMsecs);
    VehicleLinkManager *const manager = vehicleOf()->vehicleLinkManager();
    const QString before = manager->primaryLinkName();
    LogManager::clearCapturedMessages();
    manager->setPrimaryLinkByName(before == a->name() ? b->name() : a->name());
    QTRY_COMPARE_WITH_TIMEOUT(timesRead(QStringLiteral("The link was not changed")), 1, kWaitMsecs);
    QTest::qWait(1500);
    QCOMPARE(manager->primaryLinkName(), before);
    QVERIFY(!warningOf(*_links).isEmpty());
}

void EngineLinkTest::_afterAnErrorTheVehicleIsLost()
{
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    const Drone drone(port);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    QTRY_COMPARE_WITH_TIMEOUT(textOf(*_links, config->name()), kAnswers, kWaitMsecs);
    expectLogMessage("DroneHub.EngineHost", QtCriticalMsg, QRegularExpression(QStringLiteral("broken on purpose")));
    QVERIFY(_host->post([](EngineParts &) { throw std::runtime_error("broken on purpose"); }));
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf()->vehicleLinkManager()->communicationLost(), kWaitMsecs);
    verifyExpectedLogMessage();
    QCOMPARE(textOf(*_links, config->name()), kLost);
    QTest::qWait(3000);
    QVERIFY(vehicleOf()->vehicleLinkManager()->communicationLost());
}

/// An engine that hangs tells nothing any more, and that must not look as if the vehicle were still heard
void EngineLinkTest::_qgcCallsALinkLostWhenTheEngineSaysNothing()
{
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    const Drone drone(port);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    QTest::qWait(1500);
    QVERIFY(!vehicleOf()->vehicleLinkManager()->communicationLost());
    std::promise<void> go;
    QVERIFY(_host->post([hangs = go.get_future().share()](EngineParts &) { hangs.wait(); }));
    const bool lost = QTest::qWaitFor([]() { return vehicleOf()->vehicleLinkManager()->communicationLost(); }, kWaitMsecs);
    go.set_value();
    QVERIFY(lost);
    QTRY_VERIFY_WITH_TIMEOUT(!vehicleOf()->vehicleLinkManager()->communicationLost(), kWaitMsecs);
}

/// The engine hangs. QGC calls the vehicle lost by itself, and the list of the links said "The vehicle answers us" in the same window
/// (review of #311): what the engine said last is not what is known now
void EngineLinkTest::_whatASilentEngineSaidLastIsNotShown()
{
    const QString notKnown = QStringLiteral("Not known: the app does not answer");
    const QString silent = QStringLiteral("The part of the app that talks to the vehicle does not answer. What the links are like is not known.");
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    const Drone drone(port);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    const auto heard = [&]() { const QString text = textOf(*_links, config->name()); return text == kSeen || text == kAnswers; };
    QTRY_VERIFY_WITH_TIMEOUT(heard(), kWaitMsecs);
    QCOMPARE(warningOf(*_links), QString());

    std::promise<void> go;
    QVERIFY(_host->post([hangs = go.get_future().share()](EngineParts &) { hangs.wait(); }));
    const bool said = QTest::qWaitFor([&]() { return textOf(*_links, config->name()) == notKnown; }, kWaitMsecs);
    const QString warning = warningOf(*_links);
    const QStringList warnings = _links->state()->warnings();
    const bool lost = vehicleOf()->vehicleLinkManager()->communicationLost();
    go.set_value();
    QVERIFY(said);
    QCOMPARE(warning, silent);
    QCOMPARE(warnings, QStringList(silent));
    QVERIFY(lost);                      // QGC has said so first: the two do not contradict each other
    // It answers again: what it says now is shown, and the warning is gone without a word
    QTRY_VERIFY_WITH_TIMEOUT(heard(), kWaitMsecs);
    QTRY_COMPARE_WITH_TIMEOUT(warningOf(*_links), QString(), kWaitMsecs);
    QTRY_VERIFY_WITH_TIMEOUT(!vehicleOf()->vehicleLinkManager()->communicationLost(), kWaitMsecs);
}

/// The engine works. The app itself stands still for five seconds (a slow disk, a long calculation), or simply runs for longer than
/// the engine may be silent: nobody is told that the engine does not answer. The pilot would hear it read out in flight
void EngineLinkTest::_anAppThatStandsStillDoesNotBlameTheEngine()
{
    const QString notKnown = QStringLiteral("Not known: the app does not answer");
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    const Drone drone(port);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);
    const auto heard = [&]() { const QString text = textOf(*_links, config->name()); return text == kSeen || text == kAnswers; };
    QTRY_VERIFY_WITH_TIMEOUT(heard(), kWaitMsecs);
    int blamed = 0;
    // The connection ends with this function: what it counts into is on this function's stack
    const QObject untilHere;
    (void) connect(_links->state(), &EngineState::changed, &untilHere, [&]() {
        blamed += !_links->state()->warnings().isEmpty() || textOf(*_links, config->name()) == notKnown;
    });
    QTest::qWait(6000);                 // longer than the engine may be silent, and it answers all the time
    QCOMPARE(blamed, 0);
    for (int i = 0; i < 3; ++i) {
        QThread::msleep(5200);          // nothing is handled meanwhile: the answers of the engine wait, and so does the question
        QTest::qWait(1500);
        QCOMPARE(blamed, 0);
    }
    QVERIFY(heard());
}

UT_REGISTER_TEST(EngineLinkTest, TestLabel::Unit)

/// A flood of terrain on the slowest 2.4 GHz rate: the vehicle gets every heartbeat, an order at once, and never more than the width
void EngineLinkTest::_elrsGetsNoMoreThanItCarries()
{
    _engineOn();
    const quint16 port = freePort();
    SharedLinkConfigurationPtr config = udp(port);
    config->setElrsRate(QStringLiteral("100Hz"));
    const uint32_t width = ElrsRates::bytesPerSecond(config->elrsRate());
    QCOMPARE(width, 96u);
    QVERIFY(LinkManager::instance()->createConnectedLink(config));
    const Drone drone(port);
    QTRY_VERIFY_WITH_TIMEOUT(vehicleOf(), kWaitMsecs);

    const Clock::time_point from = Clock::now();
    Clock::time_point order{};
    for (int i = 0; i < 200; ++i) {
        mavlink_message_t message;
        mavlink_terrain_data_t terrain{};
        terrain.data[15] = 1;
        (void) mavlink_msg_terrain_data_encode(255, MAV_COMP_ID_MISSIONPLANNER, &message, &terrain);
        const SharedLinkInterfacePtr link = vehicleOf()->vehicleLinkManager()->primaryLink().lock();
        QVERIFY(link);
        QVERIFY(vehicleOf()->sendMessageOnLinkThreadSafe(link.get(), message));
        if (i == 100) {
            order = Clock::now();
            vehicleOf()->sendMavCommand(MAV_COMP_ID_AUTOPILOT1, MAV_CMD_USER_1, false);
        }
        QTest::qWait(50);
    }
    const double seconds = std::chrono::duration<double>(Clock::now() - from).count();
    double bytes = 0;
    std::optional<Clock::time_point> came;
    for (const Drone::Heard &one : drone.heard()) {
        if (one.when < from) {
            continue;
        }
        bytes += one.bytes;
        if (one.command == MAV_CMD_USER_1 && !came) {
            came = one.when;
        }
    }
    // One message may have been on its way at the start, and one more than is over by now has been handed to the link
    QVERIFY2(bytes <= width * seconds + 2 * MAVLINK_MAX_PACKET_LEN, qPrintable(QStringLiteral("%1 in %2 s").arg(bytes).arg(seconds)));
    QVERIFY2(bytes >= width * seconds / 2, qPrintable(QStringLiteral("%1 in %2 s").arg(bytes).arg(seconds)));
    const int beats = countSince(drone.heard(MAVLINK_MSG_ID_HEARTBEAT), from);
    QVERIFY2(beats >= int(seconds) - 1, qPrintable(QStringLiteral("%1 in %2 s").arg(beats).arg(seconds)));
    QVERIFY(came);
    QVERIFY2(*came - order < 2s, qPrintable(QString::number(std::chrono::duration<double>(*came - order).count())));
}

/// Edited in the dialog, which works on a copy, and there again after the next start
void EngineLinkTest::_elrsRateIsKept()
{
    const QStringList rates = ElrsRates::names();
    QCOMPARE(rates.size(), 19);
    for (qsizetype i = 0; i < rates.size(); ++i) {
        QVERIFY(ElrsRates::bytesPerSecond(rates[i]) >= (i > 0 ? ElrsRates::bytesPerSecond(rates[i - 1]) : 1));
    }
    QCOMPARE(ElrsRates::bytesPerSecond(QString()), 0u);
    QCOMPARE(ElrsRates::bytesPerSecond(QStringLiteral("250 Hz")), 0u);

    const UDPConfiguration made(QStringLiteral("udp of the test"));
    QVERIFY(made.elrsRate().isEmpty());
    const std::unique_ptr<LinkConfiguration> edited(LinkConfiguration::duplicateSettings(&made));
    const QSignalSpy changed(edited.get(), &LinkConfiguration::elrsRateChanged);
    edited->setElrsRate(QStringLiteral("250Hz"));
    QCOMPARE(changed.count(), 1);
    UDPConfiguration saved(QStringLiteral("udp of the test"));
    saved.copyFrom(edited.get());
    QCOMPARE(saved.elrsRate(), QStringLiteral("250Hz"));
    const std::unique_ptr<LinkConfiguration> again(LinkConfiguration::duplicateSettings(&saved));
    QCOMPARE(again->elrsRate(), QStringLiteral("250Hz"));

    LinkManager *const links = LinkManager::instance();
    const QString name = QStringLiteral("elrs of the test");
    UDPConfiguration *const second = new UDPConfiguration(name);
    second->setElrsRate(QStringLiteral("50Hz"));
    const SharedLinkConfigurationPtr secondInList = links->addConfiguration(second);
    links->saveLinkConfigurationList();
    links->loadLinkConfigurationList();             // adds what it reads to what is there
    QList<LinkConfiguration *> read;
    auto *const all = links->property("linkConfigurations").value<QmlObjectListModel *>();        // as QML sees them
    QVERIFY(all);
    for (int i = 0; i < all->count(); ++i) {
        auto *const one = qobject_cast<LinkConfiguration *>((*all)[i]);
        if (one->name() == name) {
            read.append(one);
        }
    }
    QCOMPARE(read.size(), 2);
    QCOMPARE(read[1]->elrsRate(), QStringLiteral("50Hz"));
    for (LinkConfiguration *const one : std::as_const(read)) {
        links->removeConfiguration(one);
    }
}
