#include "MAVLinkLib.h"          // before the engine, as in all files that need both (engine.cmake)

#include "EngineParts.h"

#include "Decoder.h"

#include "EngineCommandsTest.h"
#include "FreePort.h"
#include "Georgian.h"

#include "CustomPlugin.h"
#include "EngineCommands.h"
#include "EngineHost.h"
#include "EngineLinks.h"
#include "EnginePlans.h"
#include "LinkManager.h"
#include "MultiVehicleManager.h"
#include "ParameterManager.h"
#include "QmlObjectListModel.h"
#include "UDPLink.h"
#include "Vehicle.h"
#include "VehicleLinkManager.h"

#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtNetwork/QUdpSocket>
#include <QtTest/QTest>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <climits>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

constexpr int kWaitMsecs = 20000;
constexpr uint8_t kVehicle = 1;
constexpr uint32_t kStabilize = 0, kAuto = 3, kGuided = 4, kRtl = 6, kLand = 9;

CustomPlugin *plugin()
{
    return qobject_cast<CustomPlugin *>(QGCCorePlugin::instance());
}

/// An ArduCopter as far as it is asked for here: a few parameters, a plan as it gets it, empty at first, and it does what it is ordered. On a thread of its
/// own; everything of it under `mutex`
class Copter
{
public:
    explicit Copter(quint16 port, uint8_t type = MAV_TYPE_QUADROTOR, int itsWholeLists = INT_MAX, uint8_t id = kVehicle)
        : wholeLists(itsWholeLists), _port(port), _type(type), _id(id), _thread([this]() { _run(); })
    {
    }
    ~Copter()
    {
        _stop = true;
        _thread.join();
    }

    void set(const std::function<void(Copter &)> &what)
    {
        const std::lock_guard lock(_mutex);
        what(*this);
    }
    template <typename Result>
    Result get(Result Copter::*what) const
    {
        const std::lock_guard lock(_mutex);
        return this->*what;
    }
    /// The orders of this kind that have come
    std::vector<mavlink_command_long_t> orders(uint16_t command) const
    {
        const std::lock_guard lock(_mutex);
        std::vector<mavlink_command_long_t> result;
        std::copy_if(heard.begin(), heard.end(), std::back_inserter(result), [command](const auto &one) { return one.command == command; });
        return result;
    }
    int count(uint16_t command) const { return int(orders(command).size()); }

    bool armed = false;
    uint32_t mode = kStabilize;
    bool answersParams = true;
    bool silent = false;                    ///< the link is cut: it says nothing, and nothing arrives
    int wholeLists = INT_MAX;               ///< after so many lists only three parameters of a list are sent, and none by its index
    int lists = 0;                          ///< so many were asked for
    std::map<uint16_t, int> loses;          ///< so many of these do not arrive
    bool refusesToArm = false;
    bool refusesToTakeOff = false;
    bool saysWhy = false;
    int setModes = 0;                       ///< SET_MODE, the old message
    std::map<std::string, float> params{{"FS_THR_ENABLE", 1}, {"FENCE_ENABLE", 0}, {"RTL_ALT", 1500}, {"BATT_LOW_VOLT", 10.5f}, {"SOMETHING", 7}};
    std::vector<mavlink_command_long_t> heard;
    std::map<uint8_t, std::vector<mavlink_mission_item_int_t>> plan;        ///< by MAV_MISSION_TYPE

private:
    void _run()
    {
        QUdpSocket socket;
        (void) socket.bind(QHostAddress::LocalHost, 0);
        _socket = &socket;
        dh::Decoder decoder;
        Clock::time_point next = Clock::now();
        while (!_stop) {
            if (Clock::now() >= next) {
                next += 200ms;
                const std::lock_guard lock(_mutex);
                if (!silent) {
                    _beat();
                }
            }
            (void) socket.waitForReadyRead(5);
            while (socket.hasPendingDatagrams()) {
                QByteArray data(socket.pendingDatagramSize(), Qt::Uninitialized);
                (void) socket.readDatagram(data.data(), data.size());
                decoder.feed({reinterpret_cast<const uint8_t *>(data.constData()), size_t(data.size())}, [this](const mavlink_message_t &message) {
                    const std::lock_guard lock(_mutex);
                    if (!silent) {
                        _hears(message);
                    }
                });
            }
        }
    }

    void _beat()
    {
        mavlink_message_t message;
        (void) mavlink_msg_heartbeat_pack_status(_id, MAV_COMP_ID_AUTOPILOT1, &_status, &message, _type, MAV_AUTOPILOT_ARDUPILOTMEGA,
                                                 MAV_MODE_FLAG_CUSTOM_MODE_ENABLED | (armed ? MAV_MODE_FLAG_SAFETY_ARMED : 0), mode,
                                                 _flies ? MAV_STATE_ACTIVE : MAV_STATE_STANDBY);
        _send(message);
    }

    void _hears(const mavlink_message_t &message)
    {
        mavlink_message_t answer;
        switch (message.msgid) {
        case MAVLINK_MSG_ID_TIMESYNC:
            if (mavlink_msg_timesync_get_tc1(&message) == 0) {
                const int64_t now = std::chrono::nanoseconds(Clock::now().time_since_epoch()).count();
                (void) mavlink_msg_timesync_pack_status(_id, MAV_COMP_ID_AUTOPILOT1, &_status, &answer, now,
                                                        mavlink_msg_timesync_get_ts1(&message), message.sysid, message.compid);
                _send(answer);
            }
            break;
        case MAVLINK_MSG_ID_PARAM_REQUEST_LIST:
            ++lists;
            for (auto one = params.begin(); answersParams && one != params.end() && (lists <= wholeLists || std::distance(params.begin(), one) < 3); ++one) {
                _param(*one, uint16_t(std::distance(params.begin(), one)));
            }
            break;
        case MAVLINK_MSG_ID_PARAM_REQUEST_READ: {
            char name[17] = {};
            (void) mavlink_msg_param_request_read_get_param_id(&message, name);
            const int index = mavlink_msg_param_request_read_get_param_index(&message);
            const auto one = index < 0 ? params.find(name) : index < int(params.size()) ? std::next(params.begin(), index) : params.end();
            if (answersParams && one != params.end() && (index < 0 || lists <= wholeLists)) {
                _param(*one, index < 0 ? UINT16_MAX : uint16_t(index));
            }
            break;
        }
        case MAVLINK_MSG_ID_MISSION_REQUEST_LIST:
            (void) mavlink_msg_mission_count_pack_status(_id, MAV_COMP_ID_AUTOPILOT1, &_status, &answer, message.sysid, message.compid,
                                                         uint16_t(plan[mavlink_msg_mission_request_list_get_mission_type(&message)].size()),
                                                         mavlink_msg_mission_request_list_get_mission_type(&message), 0);
            _send(answer);
            break;
        case MAVLINK_MSG_ID_MISSION_REQUEST_INT: {
            const std::vector<mavlink_mission_item_int_t> &items = plan[mavlink_msg_mission_request_int_get_mission_type(&message)];
            const uint16_t seq = mavlink_msg_mission_request_int_get_seq(&message);
            if (seq < items.size()) {
                mavlink_mission_item_int_t item = items[seq];
                item.target_system = message.sysid;
                item.target_component = message.compid;
                (void) mavlink_msg_mission_item_int_encode_status(_id, MAV_COMP_ID_AUTOPILOT1, &_status, &answer, &item);
                _send(answer);
            }
            break;
        }
        case MAVLINK_MSG_ID_MISSION_COUNT:
            _upload.assign(mavlink_msg_mission_count_get_count(&message), {});
            _takes(message, mavlink_msg_mission_count_get_mission_type(&message), 0);
            break;
        case MAVLINK_MSG_ID_MISSION_ITEM_INT: {
            mavlink_mission_item_int_t item;
            mavlink_msg_mission_item_int_decode(&message, &item);
            if (item.seq < _upload.size()) {
                _upload[item.seq] = item;
                _takes(message, item.mission_type, uint16_t(item.seq + 1));
            }
            break;
        }
        case MAVLINK_MSG_ID_SET_MODE:
            ++setModes;
            break;
        case MAVLINK_MSG_ID_COMMAND_LONG: {
            mavlink_command_long_t command;
            mavlink_msg_command_long_decode(&message, &command);
            _does(command, message);
            break;
        }
        default:
            break;
        }
    }

    /// Asks for the next item of an upload, or has them all
    void _takes(const mavlink_message_t &from, uint8_t type, uint16_t next)
    {
        mavlink_message_t answer;
        if (next < _upload.size()) {
            (void) mavlink_msg_mission_request_int_pack_status(_id, MAV_COMP_ID_AUTOPILOT1, &_status, &answer, from.sysid, from.compid, next, type);
        } else {
            plan[type] = _upload;
            (void) mavlink_msg_mission_ack_pack_status(_id, MAV_COMP_ID_AUTOPILOT1, &_status, &answer, from.sysid, from.compid, MAV_MISSION_ACCEPTED, type, 0);
        }
        _send(answer);
    }

    void _does(const mavlink_command_long_t &command, const mavlink_message_t &message)
    {
        heard.push_back(command);
        if (const auto lost = loses.find(command.command); lost != loses.end() && lost->second-- > 0) {
            return;
        }
        uint8_t result = MAV_RESULT_ACCEPTED;
        mavlink_message_t said;
        switch (command.command) {
        case MAV_CMD_COMPONENT_ARM_DISARM:
            if (command.param1 == 1 && refusesToArm) {
                result = MAV_RESULT_FAILED;
                _say("Arm: Compass not calibrated");
            } else {
                armed = command.param1 == 1;
                _flies = _flies && armed;
            }
            break;
        case MAV_CMD_DO_SET_MODE:
            mode = uint32_t(command.param2);
            break;
        case MAV_CMD_NAV_TAKEOFF:
            if (refusesToTakeOff) {
                result = MAV_RESULT_FAILED;
                if (saysWhy) {
                    _say("Takeoff: waiting for home");
                }
                break;
            }
            _flies = true;
            break;
        case MAV_CMD_MISSION_START:
            mode = kAuto;
            break;
        case MAV_CMD_REQUEST_MESSAGE:
            if (command.param1 == float(MAVLINK_MSG_ID_AUTOPILOT_VERSION)) {
                mavlink_autopilot_version_t version{};
                version.uid = 77;
                version.flight_sw_version = 0x040703ff;
                (void) mavlink_msg_autopilot_version_encode_status(_id, MAV_COMP_ID_AUTOPILOT1, &_status, &said, &version);
                _send(said);
            } else if (command.param1 == float(MAVLINK_MSG_ID_SYSTEM_TIME)) {
                const auto since = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - _began + 60s).count();
                (void) mavlink_msg_system_time_pack_status(_id, MAV_COMP_ID_AUTOPILOT1, &_status, &said, 0, uint32_t(since));
                _send(said);
            } else {
                result = MAV_RESULT_UNSUPPORTED;
            }
            break;
        default:
            break;
        }
        mavlink_message_t answer;
        (void) mavlink_msg_command_ack_pack_status(_id, MAV_COMP_ID_AUTOPILOT1, &_status, &answer, command.command, result, 0, 0, message.sysid, message.compid);
        _send(answer);
        _beat();
    }

    void _param(const std::pair<const std::string, float> &one, uint16_t index)
    {
        mavlink_message_t message;
        char name[16] = {};
        std::copy_n(one.first.begin(), std::min<size_t>(one.first.size(), sizeof(name)), name);
        (void) mavlink_msg_param_value_pack_status(_id, MAV_COMP_ID_AUTOPILOT1, &_status, &message, name, one.second, MAV_PARAM_TYPE_REAL32,
                                                   uint16_t(params.size()), index);
        _send(message);
    }

    void _say(const char *what)
    {
        char text[MAVLINK_MSG_STATUSTEXT_FIELD_TEXT_LEN] = {};      // all of it is read
        (void) qstrncpy(text, what, sizeof(text));
        mavlink_message_t said;
        (void) mavlink_msg_statustext_pack_status(_id, MAV_COMP_ID_AUTOPILOT1, &_status, &said, MAV_SEVERITY_CRITICAL, text, 0, 0);
        _send(said);
    }

    void _send(const mavlink_message_t &message)
    {
        uint8_t data[MAVLINK_MAX_PACKET_LEN];
        const uint16_t size = mavlink_msg_to_send_buffer(data, &message);
        (void) _socket->writeDatagram(reinterpret_cast<const char *>(data), size, QHostAddress::LocalHost, _port);
    }

    const quint16 _port;
    const uint8_t _type;
    const uint8_t _id;
    const Clock::time_point _began = Clock::now();
    bool _flies = false;
    std::vector<mavlink_mission_item_int_t> _upload;
    QUdpSocket *_socket = nullptr;
    mavlink_status_t _status{};
    mutable std::mutex _mutex;
    std::atomic<bool> _stop = false;
    std::thread _thread;            // the last one: it uses all of the others
};

SharedLinkConfigurationPtr udp(quint16 port)
{
    auto *const config = new UDPConfiguration(QStringLiteral("udp of the test"));
    config->setDynamic(true);
    config->setLocalPort(port);
    return LinkManager::instance()->addConfiguration(config);
}

Vehicle *vehicleOf(int id = kVehicle)
{
    return MultiVehicleManager::instance()->getVehicleById(id);
}

/// The app is connected with it, and has asked for its plan, so that nothing is being transferred
bool isThere(int id = kVehicle)
{
    return vehicleOf(id) && vehicleOf(id)->initialPlanRequestComplete();
}

const QRegularExpression kAny(QStringLiteral("."));

}  // namespace

#define CONNECT(copter, ...) \
    const quint16 port = freePort(); \
    SharedLinkConfigurationPtr config = udp(port); \
    QVERIFY(LinkManager::instance()->createConnectedLink(config)); \
    Copter copter(port __VA_OPT__(,) __VA_ARGS__); \
    QTRY_VERIFY_WITH_TIMEOUT(isThere(), 60000)

#define EVENTUALLY(what) QTRY_VERIFY_WITH_TIMEOUT(what, kWaitMsecs)

void EngineCommandsTest::init()
{
    UnitTest::init();
    MultiVehicleManager::instance()->init();
    // The small vehicle leaves out much that QGC asks for, and what QGC says of that is not what is tested here
    for (const char *const category : {"ComponentInformation.CompInfoGeneral", "Vehicle.InitialConnectStateMachine", "Vehicle.Vehicle",
                                       "FactSystem.ParameterManager", "Vehicle.VehicleLinkManager", "Vehicle.MavCommandQueue", "Utilities.StateMachine",
                                       "Utilities.StateMachine.RetryableRequestMessageState", "Utilities.QGCStateMachine",
                                       "ComponentInformation.RequestMetaDataTypeStateMachine", "FirmwarePlugin.APMFirmwarePlugin",
                                       "AutoPilotPlugins.APMAutoPilotPlugin", "DroneHub.EngineCommands"}) {
        ignoreLogMessage(category, QtWarningMsg, kAny);
    }
    // At the first takeoff QGC reads the barometer of the computer (Vehicle.cc), and most have none
    ignoreLogMessage("Utilities.QGCSensors", QtWarningMsg, QRegularExpression(QStringLiteral("[Pp]ressure")));
    ignoreLogMessage("API.QGCApplication.AppMessage", QtDebugMsg, QRegularExpression(QStringLiteral("showAppMessage")));
    // Here QGC reads the parameters and the plan itself. To arm and the mode would be a fault
    ignoreLogMessage("DroneHub.EngineLink", QtWarningMsg, QRegularExpression(QStringLiteral("QGC itself has sent (PARAM|MISSION)_")));
    ignoreLogMessage("DroneHub.EngineCommands", QtInfoMsg, QRegularExpression(QStringLiteral("before the user agrees")));
    ignoreLogMessage("DroneHub.EngineHost", QtInfoMsg, QRegularExpression(QStringLiteral("the engine")));
    ignoreLogMessage("default", QtInfoMsg, kAny);
    _linksOfApp = plugin()->engineLinks();
    _commandsOfApp = plugin()->engineCommands();
}

void EngineCommandsTest::_engineOn()
{
    _host = std::make_unique<EngineHost>();
    _links = std::make_unique<EngineLinks>(*_host);
    _commands = std::make_unique<EngineCommands>(*_host);
    plugin()->setEngineLinks(_links.get());
    plugin()->setEngineCommands(_commands.get());
    QVERIFY(_host->start());
}

void EngineCommandsTest::cleanup()
{
    QList<QPointer<QObject>> vehicles;
    for (int i = 0; i < MultiVehicleManager::instance()->vehicles()->count(); ++i) {
        vehicles.append(MultiVehicleManager::instance()->vehicles()->get(i));
    }
    LinkManager::instance()->disconnectAll();
    QTRY_VERIFY_WITH_TIMEOUT(LinkManager::instance()->links().isEmpty(), kWaitMsecs);
    QTRY_COMPARE_WITH_TIMEOUT(MultiVehicleManager::instance()->vehicles()->count(), 0, kWaitMsecs);
    // QGC deletes it 20 ms after it has left the list. Until then it takes the link of the next test for its own (the same number),
    // and dies without giving it back: "still have vehicle references"
    QTRY_VERIFY_WITH_TIMEOUT(std::all_of(vehicles.begin(), vehicles.end(), [](const auto &one) { return one.isNull(); }), kWaitMsecs);
    settleEventLoopForCleanup();
    plugin()->setEngineLinks(_linksOfApp);
    plugin()->setEngineCommands(_commandsOfApp);
    if (_host) {
        _host->stop();
    }
    _commands.reset();
    _links.reset();
    _host.reset();
    UnitTest::cleanup();
}

/// As it is for everybody who has not switched the engine on
void EngineCommandsTest::_switchedOffQgcSends()
{
    QVERIFY(!plugin()->givesOrders());
    CONNECT(copter);
    vehicleOf()->setArmedShowError(true);
    EVENTUALLY(vehicleOf()->armed());
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), 1);
    vehicleOf()->setFlightMode(vehicleOf()->rtlFlightMode());
    EVENTUALLY(copter.get(&Copter::mode) == kRtl);
    QCOMPARE(copter.count(MAV_CMD_DO_SET_MODE), 1);
    QCOMPARE(plugin()->engineCommands()->vehicleId(), 0);
}

void EngineCommandsTest::_armsOnceAfterTheCheck()
{
    _engineOn();
    QVERIFY(plugin()->givesOrders());
    CONNECT(copter);
    vehicleOf()->setArmedShowError(true);
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), 0);
    QVERIFY(_commands->checking());
    EVENTUALLY(vehicleOf()->armed());
    EVENTUALLY(_commands->vehicleId() == 0);
    QTest::qWait(5000);
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), 1);
    QCOMPARE(copter.orders(MAV_CMD_COMPONENT_ARM_DISARM)[0].param1, 1.0f);
    QCOMPARE(copter.orders(MAV_CMD_COMPONENT_ARM_DISARM)[0].param2, 0.0f);
}

void EngineCommandsTest::_disarmIsRepeated()
{
    _engineOn();
    CONNECT(copter);
    copter.set([](Copter &one) { one.armed = true; one.loses[MAV_CMD_COMPONENT_ARM_DISARM] = 2; });
    EVENTUALLY(vehicleOf()->armed());
    vehicleOf()->setArmedShowError(false);
    EVENTUALLY(!vehicleOf()->armed());
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), 3);
}

void EngineCommandsTest::_refusalIsSaid()
{
    _engineOn();
    CONNECT(copter);
    copter.set([](Copter &one) { one.refusesToArm = true; });
    expectAppMessage(QRegularExpression(QStringLiteral("not armed.*Compass not calibrated")));
    vehicleOf()->setArmedShowError(true);
    EVENTUALLY(copter.count(MAV_CMD_COMPONENT_ARM_DISARM) == 1);
    EVENTUALLY(_commands->vehicleId() == 0);
    QTest::qWait(3000);
    verifyExpectedLogMessage();
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), 1);
    QVERIFY(!vehicleOf()->armed());
}

void EngineCommandsTest::_whatHasChangedIsAgreedToFirst()
{
    _engineOn();
    CONNECT(copter);
    vehicleOf()->setArmedShowError(true);       // so the engine knows the parameters
    EVENTUALLY(vehicleOf()->armed());
    vehicleOf()->setArmedShowError(false);
    EVENTUALLY(!vehicleOf()->armed());
    const int before = copter.count(MAV_CMD_COMPONENT_ARM_DISARM);

    copter.set([](Copter &one) { one.params["RTL_ALT"] = 1000; one.params["BATT_LOW_VOLT"] = 3.3f; one.params["SOMETHING"] = 8; });
    vehicleOf()->setArmedShowError(true);
    EVENTUALLY(_commands->vehicleId() == kVehicle && !_commands->checking());
    QCOMPARE(_commands->toConfirm(), QStringList({QStringLiteral("BATT_LOW_VOLT: 10.5 -> 3.3"), QStringLiteral("RTL_ALT: 1500 -> 1000")}));
    QTest::qWait(1000);
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), before);

    // To press "arm" once more is not to agree
    vehicleOf()->setArmedShowError(true);
    EVENTUALLY(!_commands->checking());
    QCOMPARE(_commands->toConfirm().size(), 2);
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), before);

    // Something else has changed meanwhile: the user has not agreed to that
    copter.set([](Copter &one) { one.params["RTL_ALT"] = 500; });
    _commands->confirm(_commands->number());
    QVERIFY(_commands->checking());
    EVENTUALLY(!_commands->checking());
    QVERIFY(_commands->toConfirm().contains(QStringLiteral("RTL_ALT: 1000 -> 500")));
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), before);

    _commands->confirm(_commands->number());
    EVENTUALLY(vehicleOf()->armed());
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), before + 1);
    EVENTUALLY(_commands->vehicleId() == 0);
}

/// The engine compares with the values from before the loss only once. The question has to stay until the user agrees
void EngineCommandsTest::_whatHasChangedDuringALossIsAskedUntilAgreed()
{
    _engineOn();
    CONNECT(copter);
    vehicleOf()->setArmedShowError(true);       // so the engine knows the parameters
    EVENTUALLY(vehicleOf()->armed());
    vehicleOf()->setArmedShowError(false);
    EVENTUALLY(!vehicleOf()->armed());
    const int before = copter.count(MAV_CMD_COMPONENT_ARM_DISARM);

    copter.set([](Copter &one) { one.silent = true; });
    EVENTUALLY(vehicleOf()->vehicleLinkManager()->communicationLost());
    copter.set([](Copter &one) { one.params["RTL_ALT"] = 1000; one.silent = false; });
    EVENTUALLY(!vehicleOf()->vehicleLinkManager()->communicationLost());

    const QStringList asked{QStringLiteral("RTL_ALT: 1500 -> 1000")};
    for (int times = 0; times < 3; ++times) {   // put away without an answer, and ordered again
        vehicleOf()->setArmedShowError(true);
        EVENTUALLY(_commands->vehicleId() == kVehicle && !_commands->checking());
        QCOMPARE(_commands->toConfirm(), asked);
        _commands->cancel();
        QCOMPARE(_commands->vehicleId(), 0);
        QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), before);
    }

    vehicleOf()->setArmedShowError(true);
    EVENTUALLY(_commands->vehicleId() == kVehicle && !_commands->checking());
    QCOMPARE(_commands->toConfirm(), asked);
    _commands->confirm(_commands->number());
    EVENTUALLY(vehicleOf()->armed());
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), before + 1);
}

namespace {

/// From here, by the engine. True when the vehicle has it
bool uploads(EngineHost &host, dh::MissionPart part, uint8_t id = kVehicle)
{
    const auto done = std::make_shared<std::atomic<int>>(-1);
    (void) host.post([done, id, part](EngineParts &parts) {
        dh::MissionPlan plan;
        for (int i = 0; i < 2; ++i) {
            dh::MissionItem point{};
            point.command = part == dh::MissionPart::Rally ? MAV_CMD_NAV_RALLY_POINT : MAV_CMD_NAV_WAYPOINT;
            point.frame = MAV_FRAME_GLOBAL_RELATIVE_ALT;
            point.autocontinue = 1;
            point.x = 426600000 + 1000 * i;
            point.y = 446400000;
            point.z = 20;
            plan[part].push_back(point);
        }
        parts.missions.upload(id, plan, {}, {part},
                              [done](const std::vector<dh::Missions::Uploaded> &all) { *done = all.front().uploaded(); });
    });
    return QTest::qWaitFor([&]() { return *done >= 0; }, kWaitMsecs) && *done == 1;
}

}  // namespace

/// A part of the plan was uploaded from here and is not in the vehicle any more. The user is asked, and only the button says that it is
/// right: not to put the question away, and not to arm once more (docs/E3_PLANS_PLAN_ka.md, 20ა)
void EngineCommandsTest::_aPartThatIsGoneIsAskedAbout()
{
    _engineOn();
    CONNECT(copter);
    QVERIFY(uploads(*_host, dh::MissionPart::Rally));
    vehicleOf()->setArmedShowError(true);
    EVENTUALLY(vehicleOf()->armed());
    vehicleOf()->setArmedShowError(false);
    EVENTUALLY(!vehicleOf()->armed());
    const int before = copter.count(MAV_CMD_COMPONENT_ARM_DISARM);

    copter.set([](Copter &one) { one.plan.clear(); });
    const QStringList rally{EnginePlans::partName(MAV_MISSION_TYPE_RALLY)};
    for (int times = 0; times < 2; ++times) {
        vehicleOf()->setArmedShowError(true);
        EVENTUALLY(_commands->vehicleId() == kVehicle && !_commands->checking());
        QCOMPARE(_commands->gone(), rally);
        QVERIFY(_commands->toConfirm().isEmpty());
        _commands->confirm(_commands->number());                   // the button about parameters says nothing about this
        QVERIFY(!_commands->checking());
        if (times == 0) {
            _commands->cancel();
            QCOMPARE(_commands->vehicleId(), 0);
            QVERIFY(_commands->gone().isEmpty());
        }
    }
    QTest::qWait(1000);
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), before);

    _commands->confirmGone(_commands->number());
    QVERIFY(_commands->checking());
    EVENTUALLY(vehicleOf()->armed());
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), before + 1);
    // Disarmed before the order to arm has ended, it would count as one that may still arrive, and the next one is not sent for a while
    EVENTUALLY(_commands->vehicleId() == 0);
    vehicleOf()->setArmedShowError(false);
    EVENTUALLY(!vehicleOf()->armed());
    vehicleOf()->setArmedShowError(true);       // it is known now
    EVENTUALLY(vehicleOf()->armed());
}

/// The engine refuses a takeoff of an armed vehicle before it checks anything. The user has to read that, and not the question once more
void EngineCommandsTest::_aPartThatIsGoneDoesNotHideAnotherReason()
{
    _engineOn();
    CONNECT(copter);
    QVERIFY(uploads(*_host, dh::MissionPart::Rally));
    copter.set([](Copter &one) { one.plan.clear(); });
    vehicleOf()->guidedModeTakeoff(12);
    EVENTUALLY(!_commands->gone().isEmpty());
    copter.set([](Copter &one) { one.armed = true; });      // with the sticks
    EVENTUALLY(vehicleOf()->armed());
    expectAppMessage(QRegularExpression(QStringLiteral("takeoff has not succeeded.*armed already")));
    _commands->confirmGone(_commands->number());
    EVENTUALLY(_commands->vehicleId() == 0);
    verifyExpectedLogMessage();
    QCOMPARE(copter.count(MAV_CMD_NAV_TAKEOFF), 0);
}

/// Armed for a mission that is not there, it would only stand with turning motors
void EngineCommandsTest::_withoutItsMissionNothingIsStarted()
{
    _engineOn();
    CONNECT(copter);
    QVERIFY(uploads(*_host, dh::MissionPart::Mission));
    copter.set([](Copter &one) { one.plan.clear(); });
    vehicleOf()->startMission();
    EVENTUALLY(!_commands->gone().isEmpty());
    QVERIFY(_commands->missionGone());
    _commands->confirmGone(_commands->number());
    QTest::qWait(1000);
    QVERIFY(!_commands->checking() && _commands->missionGone());
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), 0);
    _commands->cancel();

    vehicleOf()->setArmedShowError(true);               // only to arm it is another thing
    EVENTUALLY(!_commands->gone().isEmpty());
    QVERIFY(!_commands->missionGone());
    _commands->confirmGone(_commands->number());
    EVENTUALLY(vehicleOf()->armed());
}

/// The order of the first vehicle is older, but the user reads the question about the second one. It stays, and to agree to it says nothing
/// about the other vehicle
void EngineCommandsTest::_theQuestionStaysWithItsVehicle()
{
    constexpr uint8_t kSecond = 2;
    _engineOn();
    CONNECT(first, MAV_TYPE_QUADROTOR, 1);
    const quint16 secondPort = freePort();
    SharedLinkConfigurationPtr secondConfig = udp(secondPort);
    QVERIFY(LinkManager::instance()->createConnectedLink(secondConfig));
    Copter second(secondPort, MAV_TYPE_QUADROTOR, INT_MAX, kSecond);
    QTRY_VERIFY_WITH_TIMEOUT(isThere(kSecond), 60000);
    QVERIFY(uploads(*_host, dh::MissionPart::Rally) && uploads(*_host, dh::MissionPart::Rally, kSecond));
    first.set([](Copter &one) { one.plan.clear(); });
    second.set([](Copter &one) { one.plan.clear(); });

    vehicleOf()->setArmedShowError(true);               // its parameters are still being read
    QVERIFY(_commands->checking());
    const int older = _commands->number();
    vehicleOf(kSecond)->setArmedShowError(true);
    EVENTUALLY(_commands->vehicleId() == kSecond && !_commands->gone().isEmpty());
    const int asked = _commands->number();
    QVERIFY(asked != older);

    first.set([](Copter &one) { one.wholeLists = INT_MAX; });
    QTest::qWait(8000);                                 // now the first one has its question too
    QCOMPARE(_commands->vehicleId(), int(kSecond));
    QCOMPARE(_commands->number(), asked);
    _commands->confirmGone(older);
    QCOMPARE(_commands->number(), asked);
    QVERIFY(!_commands->checking());

    _commands->confirmGone(asked);
    EVENTUALLY(vehicleOf(kSecond)->armed());
    EVENTUALLY(_commands->vehicleId() == kVehicle && !_commands->gone().isEmpty());
    _commands->confirmGone(asked);                      // once more, for a button that was pressed twice
    _commands->confirm(asked);
    QTest::qWait(1000);
    QVERIFY(!_commands->checking() && !_commands->gone().isEmpty());
    QCOMPARE(first.count(MAV_CMD_COMPONENT_ARM_DISARM), 0);
    _commands->cancel();
    QCOMPARE(_commands->vehicleId(), 0);
}

/// To agree would not arm it, so there is nothing to ask
void EngineCommandsTest::_aPartThatIsGoneIsNotAskedAboutWhenMoreIsWrong()
{
    _engineOn();
    CONNECT(copter);
    QVERIFY(uploads(*_host, dh::MissionPart::Rally));
    copter.set([](Copter &one) {
        one.plan.clear();
        mavlink_mission_item_int_t corner{};
        corner.command = MAV_CMD_NAV_FENCE_CIRCLE_INCLUSION;
        corner.frame = MAV_FRAME_GLOBAL;
        corner.param1 = 100;
        corner.x = 426600000;
        corner.y = 446400000;
        corner.mission_type = MAV_MISSION_TYPE_FENCE;
        one.plan[MAV_MISSION_TYPE_FENCE] = {corner};            // of somebody else
    });
    expectAppMessage(QRegularExpression(QStringLiteral("not armed.*geofence: The plan in the vehicle was not uploaded from here")));
    vehicleOf()->setArmedShowError(true);
    EVENTUALLY(_commands->vehicleId() == 0);
    verifyExpectedLogMessage();
    QVERIFY(_commands->gone().isEmpty());
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), 0);
}

void EngineCommandsTest::_howManyParametersAreReadIsShown()
{
    _engineOn();
    // The first list is that of the app. The engine asks for its own as soon as the app has it, before anybody arms: from the beginning
    // the vehicle has to know that this one stops
    CONNECT(copter, MAV_TYPE_QUADROTOR, 1);
    EVENTUALLY(vehicleOf()->parameterManager()->parametersReady());
    vehicleOf()->setArmedShowError(true);
    EVENTUALLY(_commands->parametersCount() == 5 && _commands->parametersRead() == 3);
    QVERIFY(_commands->checking());
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), 0);
    copter.set([](Copter &one) { one.wholeLists = INT_MAX; });
    EVENTUALLY(copter.get(&Copter::armed));
    EVENTUALLY(_commands->vehicleId() == 0);
    QCOMPARE(_commands->parametersCount(), 0);
}

void EngineCommandsTest::_cancelledIsNotArmed()
{
    _engineOn();
    CONNECT(copter);
    copter.set([](Copter &one) { one.answersParams = false; });
    vehicleOf()->setArmedShowError(true);
    QVERIFY(_commands->checking());
    _commands->cancel();
    QCOMPARE(_commands->vehicleId(), 0);
    copter.set([](Copter &one) { one.answersParams = true; });
    QTest::qWait(8000);
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), 0);
}

void EngineCommandsTest::_disarmEndsTheCheck()
{
    _engineOn();
    CONNECT(copter);
    copter.set([](Copter &one) { one.answersParams = false; });
    vehicleOf()->setArmedShowError(true);
    vehicleOf()->setArmedShowError(false);
    QCOMPARE(_commands->vehicleId(), 0);
    copter.set([](Copter &one) { one.answersParams = true; });
    QTest::qWait(8000);
    const auto orders = copter.orders(MAV_CMD_COMPONENT_ARM_DISARM);
    QVERIFY(std::all_of(orders.begin(), orders.end(), [](const auto &one) { return one.param1 == 0; }));
    QVERIFY(!copter.get(&Copter::armed));
}

void EngineCommandsTest::_modeIsRepeatedOnlyByTheEngine()
{
    _engineOn();
    CONNECT(copter);
    copter.set([](Copter &one) { one.loses[MAV_CMD_DO_SET_MODE] = 100; });
    expectAppMessage(QRegularExpression(QStringLiteral("has not changed to the flight mode RTL. The vehicle does not answer\"$")));
    vehicleOf()->guidedModeRTL(false);          // waits, and would send it 3 times itself
    QTest::qWait(kWaitMsecs);
    verifyExpectedLogMessage();
    QCOMPARE(copter.count(MAV_CMD_DO_SET_MODE), 5);
    copter.set([](Copter &one) { one.loses.clear(); });
    vehicleOf()->guidedModeLand();
    QCOMPARE(copter.get(&Copter::mode), kLand);
    QCOMPARE(copter.count(MAV_CMD_DO_SET_MODE), 6);
    QCOMPARE(copter.get(&Copter::setModes), 0);
}

/// The place to fly to goes the way of QGC, but the vehicle must not return after it
void EngineCommandsTest::_somethingNewerEndsTheRepetition()
{
    _engineOn();
    CONNECT(copter);
    copter.set([](Copter &one) { one.loses[MAV_CMD_DO_SET_MODE] = 100; });
    vehicleOf()->setFlightMode(vehicleOf()->rtlFlightMode());
    EVENTUALLY(copter.count(MAV_CMD_DO_SET_MODE) == 1);
    vehicleOf()->sendMavCommand(MAV_COMP_ID_AUTOPILOT1, MAV_CMD_DO_REPOSITION, false, -1.0f, MAV_DO_REPOSITION_FLAGS_CHANGE_MODE);
    EVENTUALLY(copter.count(MAV_CMD_DO_REPOSITION) == 1);
    const int before = copter.count(MAV_CMD_DO_SET_MODE);
    copter.set([](Copter &one) { one.loses.clear(); });
    QTest::qWait(10000);
    QCOMPARE(copter.count(MAV_CMD_DO_SET_MODE), before);
    QCOMPARE(copter.get(&Copter::mode), kStabilize);
}

/// MAVLink actions and buttons of a joystick send commands by their number
void EngineCommandsTest::_rawCommandsComeHereToo()
{
    _engineOn();
    CONNECT(copter);
    vehicleOf()->sendCommand(MAV_COMP_ID_AUTOPILOT1, MAV_CMD_COMPONENT_ARM_DISARM, true, 1);
    QVERIFY(_commands->checking());
    EVENTUALLY(vehicleOf()->armed());
    copter.set([](Copter &one) { one.loses[MAV_CMD_DO_SET_MODE] = 1; });
    vehicleOf()->sendCommand(MAV_COMP_ID_AUTOPILOT1, MAV_CMD_DO_SET_MODE, true, MAV_MODE_FLAG_CUSTOM_MODE_ENABLED, kLand);
    EVENTUALLY(copter.get(&Copter::mode) == kLand);
    QCOMPARE(copter.count(MAV_CMD_DO_SET_MODE), 2);         // QGC does not repeat this one
}

void EngineCommandsTest::_byForceNothing()
{
    _engineOn();
    CONNECT(copter);
    expectAppMessage(QRegularExpression(QStringLiteral("Not sent")));
    vehicleOf()->forceArm();
    verifyExpectedLogMessage();
    QTest::qWait(3000);
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), 0);
    QCOMPARE(_commands->vehicleId(), 0);
}

void EngineCommandsTest::_emergencyStopGoesTheOldWay()
{
    _engineOn();
    CONNECT(copter);
    copter.set([](Copter &one) { one.answersParams = false; });
    vehicleOf()->setArmedShowError(true);
    vehicleOf()->emergencyStop();
    QVERIFY(vehicleOf()->isMavCommandPending(vehicleOf()->defaultComponentId(), MAV_CMD_COMPONENT_ARM_DISARM));
    EVENTUALLY(copter.count(MAV_CMD_COMPONENT_ARM_DISARM) == 1);
    copter.set([](Copter &one) { one.answersParams = true; });
    QTest::qWait(8000);
    const auto orders = copter.orders(MAV_CMD_COMPONENT_ARM_DISARM);
    QCOMPARE(int(orders.size()), 1);            // and what was being checked is not armed any more
    QCOMPARE(orders[0].param1, 0.0f);
    QCOMPARE(orders[0].param2, 21196.0f);
}

void EngineCommandsTest::_takeoff()
{
    _engineOn();
    CONNECT(copter);
    vehicleOf()->guidedModeTakeoff(12);
    EVENTUALLY(copter.count(MAV_CMD_NAV_TAKEOFF) == 1);
    QCOMPARE(copter.orders(MAV_CMD_NAV_TAKEOFF)[0].param7, 12.0f);
    QCOMPARE(copter.get(&Copter::mode), kGuided);
    QVERIFY(copter.get(&Copter::armed));
    EVENTUALLY(_commands->vehicleId() == 0);
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), 1);
    QCOMPARE(copter.count(MAV_CMD_NAV_TAKEOFF), 1);
}

/// The motors run. The user has to read that, too
void EngineCommandsTest::_refusedTakeoffLeavesItArmed_data()
{
    QTest::addColumn<bool>("saysWhy");
    QTest::addColumn<QString>("message");
    QTest::newRow("without a reason") << false << QStringLiteral("takeoff has not succeeded. The vehicle stays armed\"$");
    QTest::newRow("with its reason") << true << QStringLiteral("takeoff has not succeeded. .*waiting for home.*. The vehicle stays armed\"$");
}

void EngineCommandsTest::_refusedTakeoffLeavesItArmed()
{
    QFETCH(bool, saysWhy);
    QFETCH(QString, message);
    _engineOn();
    CONNECT(copter);
    copter.set([saysWhy](Copter &one) { one.refusesToTakeOff = true; one.saysWhy = saysWhy; });
    expectAppMessage(QRegularExpression(message));
    vehicleOf()->guidedModeTakeoff(12);
    EVENTUALLY(copter.count(MAV_CMD_NAV_TAKEOFF) == 1);
    EVENTUALLY(_commands->vehicleId() == 0);
    verifyExpectedLogMessage();
    QVERIFY(copter.get(&Copter::armed));
    QCOMPARE(copter.count(MAV_CMD_NAV_TAKEOFF), 1);
}

void EngineCommandsTest::_mission()
{
    _engineOn();
    CONNECT(copter);
    vehicleOf()->startMission();
    EVENTUALLY(copter.count(MAV_CMD_MISSION_START) == 1);
    EVENTUALLY(copter.get(&Copter::mode) == kAuto);
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), 1);
    QCOMPARE(copter.count(MAV_CMD_DO_SET_MODE), 1);
    QCOMPARE(copter.orders(MAV_CMD_DO_SET_MODE)[0].param2, float(kGuided));
    QCOMPARE(_commands->vehicleId(), 0);
}

void EngineCommandsTest::_missionIsNotStartedInAnotherMode()
{
    _engineOn();
    CONNECT(copter);
    copter.set([](Copter &one) { one.answersParams = false; });
    vehicleOf()->startMission();
    EVENTUALLY(vehicleOf()->flightMode() == vehicleOf()->gotoFlightMode());
    vehicleOf()->setFlightMode(vehicleOf()->landFlightMode());
    copter.set([](Copter &one) { one.answersParams = true; });
    QTest::qWait(8000);
    QCOMPARE(copter.get(&Copter::mode), kLand);
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), 0);
    QCOMPARE(copter.count(MAV_CMD_MISSION_START), 0);
}

/// A plane: the engine could not bring it back
void EngineCommandsTest::_unknownModesNothingIsArmed()
{
    _engineOn();
    CONNECT(plane, MAV_TYPE_FIXED_WING);
    expectAppMessage(QRegularExpression(QStringLiteral("does not know the flight modes")));
    vehicleOf()->setArmedShowError(true);
    EVENTUALLY(_commands->vehicleId() == 0);
    verifyExpectedLogMessage();
    QTest::qWait(3000);
    QCOMPARE(plane.count(MAV_CMD_COMPONENT_ARM_DISARM), 0);
}

void EngineCommandsTest::_afterAnErrorNothingIsSent()
{
    _engineOn();
    CONNECT(copter);
    ignoreLogMessage("DroneHub.EngineHost", QtCriticalMsg, kAny);
    QVERIFY(_host->post([](EngineParts &) { throw std::runtime_error("broken on purpose"); }));
    QTRY_COMPARE_WITH_TIMEOUT(_host->state(), EngineHost::State::Failed, kWaitMsecs);
    QVERIFY(plugin()->givesOrders());
    expectAppMessage(QRegularExpression(QStringLiteral("was not sent.*broken on purpose")));
    vehicleOf()->setArmedShowError(true);
    verifyExpectedLogMessage();
    QVERIFY(!vehicleOf()->isMavCommandPending(vehicleOf()->defaultComponentId(), MAV_CMD_COMPONENT_ARM_DISARM));
    vehicleOf()->setFlightMode(vehicleOf()->rtlFlightMode());
    QTest::qWait(3000);
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), 0);
    QCOMPARE(copter.count(MAV_CMD_DO_SET_MODE), 0);
    QCOMPARE(copter.get(&Copter::setModes), 0);
}

void EngineCommandsTest::_whatTheEngineComesToTooLateIsNotGiven_data()
{
    QTest::addColumn<QString>("order");
    QTest::addColumn<QString>("message");
    QTest::newRow("arm") << QStringLiteral("arm") << QStringLiteral("was not armed. The engine has come to it too late");
    QTest::newRow("disarm") << QStringLiteral("disarm") << QStringLiteral("was not disarmed. The engine has come to it too late");
    QTest::newRow("mode") << QStringLiteral("mode") << QStringLiteral("flight mode RTL. The engine has come to it too late");
}

/// It stands still for a moment that nobody notices, and by then the pilot has done something else
void EngineCommandsTest::_whatTheEngineComesToTooLateIsNotGiven()
{
    QFETCH(QString, order);
    QFETCH(QString, message);
    ignoreLogMessage("DroneHub.EngineHost", QtWarningMsg, QRegularExpression(QStringLiteral("too late")));
    _engineOn();
    CONNECT(copter);
    if (order == QStringLiteral("disarm")) {
        copter.set([](Copter &one) { one.armed = true; });
        EVENTUALLY(vehicleOf()->armed());
    }
    std::promise<void> go;
    QVERIFY(_host->post([hangs = go.get_future().share()](EngineParts &) { hangs.wait(); }));
    expectAppMessage(QRegularExpression(message));
    if (order == QStringLiteral("mode")) {
        vehicleOf()->setFlightMode(vehicleOf()->rtlFlightMode());
    } else {
        vehicleOf()->setArmedShowError(order == QStringLiteral("arm"));
    }
    QTest::qWait(3200);                 // EngineHost::kOrderGoodFor
    const bool answers = _host->answers();
    go.set_value();
    QVERIFY(answers);                   // or this is the other test
    QTest::qWait(5000);
    verifyExpectedLogMessage();
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), 0);
    QCOMPARE(copter.count(MAV_CMD_DO_SET_MODE), 0);
    QCOMPARE(_commands->vehicleId(), 0);
}

void EngineCommandsTest::_whatWasSentBeforeAHangIsNotSentAgain_data()
{
    QTest::addColumn<bool>("disarms");
    QTest::newRow("RTL") << false;
    QTest::newRow("disarm") << true;
}

/// It did not arrive, and after the hang the pilot may have taken over with his transmitter
void EngineCommandsTest::_whatWasSentBeforeAHangIsNotSentAgain()
{
    QFETCH(bool, disarms);
    const uint16_t command = disarms ? MAV_CMD_COMPONENT_ARM_DISARM : MAV_CMD_DO_SET_MODE;
    ignoreLogMessage("DroneHub.EngineHost", QtWarningMsg, QRegularExpression(QStringLiteral("too late|does not answer")));
    _engineOn();
    CONNECT(copter);
    copter.set([command](Copter &one) { one.armed = true; one.loses[command] = 1; });
    EVENTUALLY(vehicleOf()->armed());
    const uint32_t before = copter.get(&Copter::mode);
    if (disarms) {
        vehicleOf()->setArmedShowError(false);
    } else {
        vehicleOf()->setFlightMode(vehicleOf()->rtlFlightMode());
    }
    EVENTUALLY(copter.count(command) == 1);
    std::promise<void> go;
    QVERIFY(_host->post([hangs = go.get_future().share()](EngineParts &) { hangs.wait(); }));
    QTest::qWait(8000);
    expectAppMessage(QRegularExpression(QStringLiteral("The engine did not answer for some seconds, and the command is not repeated")));
    go.set_value();
    QTest::qWait(8000);
    verifyExpectedLogMessage();
    QCOMPARE(copter.count(command), 1);
    QVERIFY(copter.get(&Copter::armed));
    QCOMPARE(copter.get(&Copter::mode), before);
}

/// The computer sleeps: the screen stands still with the engine, and its questions do not count as unanswered
void EngineCommandsTest::_nothingIsArmedAfterASleep()
{
    ignoreLogMessage("DroneHub.EngineHost", QtWarningMsg, QRegularExpression(QStringLiteral("too late|does not answer")));
    _engineOn();
    CONNECT(copter);
    copter.set([](Copter &one) { one.answersParams = false; });
    vehicleOf()->setArmedShowError(true);
    QTest::qWait(500);
    QVERIFY(_commands->checking());
    copter.set([](Copter &one) { one.answersParams = true; });
    expectAppMessage(QRegularExpression(QStringLiteral("was not armed. The engine did not answer for some seconds")));
    QVERIFY(_host->post([](EngineParts &) { std::this_thread::sleep_for(10s); }));
    std::this_thread::sleep_for(10s);
    QTest::qWait(8000);
    verifyExpectedLogMessage();
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), 0);
    QVERIFY(!copter.get(&Copter::armed));
    QCOMPARE(_commands->vehicleId(), 0);
}

/// The check before arming is open when the engine hangs. After a minute nobody waits for the motors any more
void EngineCommandsTest::_anEngineThatHungArmsNothingWhenItGoesOn()
{
    ignoreLogMessage("DroneHub.EngineHost", QtWarningMsg, QRegularExpression(QStringLiteral("too late|does not answer")));
    _engineOn();
    CONNECT(copter);
    copter.set([](Copter &one) { one.answersParams = false; });
    vehicleOf()->setArmedShowError(true);
    QTest::qWait(500);
    QVERIFY(_commands->checking());
    std::promise<void> go;
    QVERIFY(_host->post([hangs = go.get_future().share()](EngineParts &) { hangs.wait(); }));
    expectAppMessage(QRegularExpression(QStringLiteral("not known whether the vehicle is armed: look at it. The engine does not answer")));
    const bool noticed = QTest::qWaitFor([this]() { return !_host->answers(); }, kWaitMsecs);
    const int open = _commands->vehicleId();
    QTest::qWait(100);
    verifyExpectedLogMessage();
    expectAppMessage(QRegularExpression(QStringLiteral("order was not sent: the engine does not answer")));
    vehicleOf()->setFlightMode(vehicleOf()->rtlFlightMode());
    verifyExpectedLogMessage();
    copter.set([](Copter &one) { one.answersParams = true; });
    go.set_value();
    QVERIFY(noticed);
    QCOMPARE(open, 0);
    EVENTUALLY(_host->answers());
    QTest::qWait(8000);
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), 0);
    QCOMPARE(copter.count(MAV_CMD_DO_SET_MODE), 0);
    QVERIFY(!copter.get(&Copter::armed));

    // And the next one is an order as always
    vehicleOf()->setArmedShowError(true);
    EVENTUALLY(vehicleOf()->armed());
    QCOMPARE(copter.count(MAV_CMD_COMPONENT_ARM_DISARM), 1);
}

/// The pilot reads them. A reason that the engine gets later has to get its text too
void EngineCommandsTest::_everyReasonHasAGeorgianText()
{
    const QMap<QString, QString> georgian = georgianOf(QStringLiteral("EngineCommands"));
    const QRegularExpression letter(QStringLiteral("[\u10D0-\u10FF]"));
    using Reason = dh::Commands::Reason;
    QVERIFY(EngineCommands::causeText(int(Reason::None)).isEmpty());
    QStringList seen;
    for (int reason = 1; reason <= int(Reason::NotSeenRising); ++reason) {
        const QString text = EngineCommands::causeText(reason);
        QVERIFY2(!text.isEmpty(), qPrintable(QStringLiteral("reason %1 has no text").arg(reason)));
        QVERIFY2(!seen.contains(text), qPrintable(text));
        seen << text;
        QVERIFY2(georgian.value(text).contains(letter), qPrintable(text));
    }
    QVERIFY(EngineCommands::causeText(int(Reason::NotSeenRising) + 1).isEmpty());
}

UT_REGISTER_TEST(EngineCommandsTest, TestLabel::Unit)
