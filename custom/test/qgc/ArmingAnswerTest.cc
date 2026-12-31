#include "ArmingAnswerTest.h"

#include "FirmwarePlugin.h"
#include "LogManager.h"
#include "MAVLinkProtocol.h"
#include "MockLink.h"
#include "Vehicle.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QRegularExpression>
#include <QtCore/QTimer>
#include <QtTest/QTest>

UT_REGISTER_TEST(ArmingAnswerTest, TestLabel::Integration, TestLabel::Vehicle)

namespace {

constexpr int kNoAnswer = -1;
constexpr int kNever = -1;
constexpr int kOurs = -2;           ///< Later::target: this ground station
constexpr int kAnother = 201;       ///< Later::target: not this one
constexpr int kWithin = 13000;      ///< ms: the screen stands still while the app waits

enum Start { Px4Mission, Px4Takeoff, ApmMission, ApmGuidedTakeoff };
enum Text { Nothing, Refused, NotConfirmed };

} // namespace

void ArmingAnswerTest::init()
{
    VehicleTestManualConnect::init();
    // Said by the simulated vehicle and by the commands that it does not answer, not by what is tested here
    ignoreLogMessage("ComponentInformation.CompInfoGeneral", QtWarningMsg, QRegularExpression("schema validation"));
    ignoreLogMessage("FirmwarePlugin.ParameterMetaData", QtWarningMsg, QRegularExpression("Skipping invalid enum value"));
    ignoreLogMessage("API.QGCApplication.AppMessage", QtDebugMsg, QRegularExpression("showAppMessage"));
    ignoreLogMessage("Vehicle.MavCommandQueue", QtWarningMsg, QRegularExpression("Giving up sending command"));
    ignoreLogMessage("default", QtInfoMsg, QRegularExpression("."));
    ignoreLogMessage("Utilities.QGCSensors", QtWarningMsg, QRegularExpression("Pressure|pressure"));     // a computer without one
    _commands.clear();
}

void ArmingAnswerTest::cleanup()
{
    VehicleTestManualConnect::cleanup();
}

/// A vehicle on the ground, not armed. From here on this test stands between the app and the simulated vehicle
void ArmingAnswerTest::_connect(MAV_AUTOPILOT autopilot)
{
    _connectMockLink(autopilot);
    QVERIFY(_vehicle);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->initialPlanRequestComplete(), 20000);
    QTRY_VERIFY_WITH_TIMEOUT(!qIsNaN(_vehicle->altitudeAMSL()->rawValue().toDouble()), TestTimeout::mediumMs());
    mockLink()->setArmed(false);
    QTRY_VERIFY_WITH_TIMEOUT(!_vehicle->armed(), TestTimeout::mediumMs());
    (void) connect(_vehicle, &Vehicle::mavlinkMessageReceived, this, [this](const mavlink_message_t &message) {
        if (message.msgid == MAVLINK_MSG_ID_HEARTBEAT && message.compid == MAV_COMP_ID_AUTOPILOT1) {
            mavlink_msg_heartbeat_decode(&message, &_heartbeat);
        }
    });
    QVERIFY(QObject::disconnect(mockLink(), &MockLink::writeBytesQueuedSignal, nullptr, nullptr));
    (void) connect(mockLink(), &MockLink::writeBytesQueuedSignal, this, &ArmingAnswerTest::_fromTheApp, Qt::QueuedConnection);
}

void ArmingAnswerTest::_fromTheApp(const QByteArray &bytes)
{
    mavlink_message_t buffer{};
    mavlink_status_t parser{};
    for (const char byte : bytes) {
        mavlink_message_t message{};
        mavlink_status_t status{};
        if (mavlink_frame_char_buffer(&buffer, &parser, static_cast<uint8_t>(byte), &message, &status) == MAVLINK_FRAMING_OK
            && _handled(message)) {
            return;
        }
    }
    if (mockLink()) {
        (void) QMetaObject::invokeMethod(mockLink(), "_writeBytesQueued", Qt::DirectConnection, Q_ARG(QByteArray, bytes));
    }
}

/// true: MockLink does not get it
bool ArmingAnswerTest::_handled(const mavlink_message_t &message)
{
    if (message.msgid != MAVLINK_MSG_ID_COMMAND_LONG) {
        return false;
    }
    const int command = mavlink_msg_command_long_get_command(&message);
    _commands.append(command);
    if (command != MAV_CMD_COMPONENT_ARM_DISARM) {
        return false;
    }
    if (_armedAfterMs != kNever) {
        // Of this vehicle: a late one must not arm that of the next case
        QTimer::singleShot(_armedAfterMs, Qt::PreciseTimer, _vehicle, [this]() { _saysArmed(); });
    }
    if (_answer != kNoAnswer) {
        mockLink()->sendUnexpectedCommandAck(MAV_CMD_COMPONENT_ARM_DISARM, static_cast<MAV_RESULT>(_answer));
    }
    for (const Later &later : std::as_const(_later)) {
        QTimer::singleShot(later.msecs, Qt::PreciseTimer, _vehicle, [this, later]() {
            _answers(later.result, later.target);
        });
    }
    return true;
}

/// As MockLink::sendUnexpectedCommandAck, but for the ground station `target`
void ArmingAnswerTest::_answers(int result, int target)
{
    if (!mockLink()) {
        return;
    }
    const int station = (target == kOurs) ? MAVLinkProtocol::instance()->getSystemId() : target;
    Q_ASSERT(station != MAVLinkProtocol::instance()->getSystemId() || target == kOurs);
    mavlink_message_t message{};
    (void) mavlink_msg_command_ack_pack_chan(static_cast<uint8_t>(_vehicle->id()), MAV_COMP_ID_AUTOPILOT1, mockLink()->outgoingMavlinkChannel(),
                                             &message, MAV_CMD_COMPONENT_ARM_DISARM, static_cast<uint8_t>(result), 0, 0,
                                             static_cast<uint8_t>(station), (station == 0) ? 0 : MAV_COMP_ID_MISSIONPLANNER);
    mockLink()->respondWithMavlinkMessage(message);
}

/// With a heartbeat at once: the next one of MockLink comes up to a second later
void ArmingAnswerTest::_saysArmed()
{
    if (!mockLink()) {
        return;
    }
    mockLink()->setArmed(true);
    mavlink_heartbeat_t heartbeat = _heartbeat;
    heartbeat.base_mode |= MAV_MODE_FLAG_SAFETY_ARMED;
    mavlink_message_t message{};
    (void) mavlink_msg_heartbeat_encode_chan(static_cast<uint8_t>(_vehicle->id()), MAV_COMP_ID_AUTOPILOT1,
                                             mockLink()->outgoingMavlinkChannel(), &message, &heartbeat);
    mockLink()->respondWithMavlinkMessage(message);
}

int ArmingAnswerTest::_sent(int command) const
{
    return static_cast<int>(_commands.count(command));
}

/// What the user has read after so many messages
QStringList ArmingAnswerTest::_said(qsizetype since) const
{
    QStringList said;
    const auto messages = LogManager::capturedMessages();
    for (qsizetype i = since; i < messages.size(); ++i) {
        if (messages[i].category == QStringLiteral("API.QGCApplication.AppMessage")) {
            said.append(messages[i].message);
        }
    }
    return said;
}

void ArmingAnswerTest::_whatIsSaid_data()
{
    QTest::addColumn<int>("start");
    QTest::addColumn<int>("answer");
    QTest::addColumn<QList<Later>>("later");
    QTest::addColumn<int>("armedAfter");
    QTest::addColumn<int>("text");
    QTest::addColumn<int>("within");

    static constexpr struct { const char *name; Start start; } kStarts[] = {
        {"PX4 mission", Px4Mission}, {"PX4 takeoff", Px4Takeoff}, {"ArduPilot mission", ApmMission}, {"ArduPilot takeoff", ApmGuidedTakeoff},
    };
    for (const auto &[name, start] : kStarts) {
        const auto row = [name, start](const char *what, int answer, int armedAfter, Text text, const QList<Later> &later = {},
                                       int within = kWithin) {
            QTest::addRow("%s: %s", name, what) << int(start) << answer << later << armedAfter << int(text) << within;
        };
        row("accepted, armed at once", MAV_RESULT_ACCEPTED, 0, Nothing);
        // One heartbeat of PX4 is lost, or the vehicle is slow: they come 1.0 to 1.25 s apart
        row("accepted, the heartbeat comes late", MAV_RESULT_ACCEPTED, 2200, Nothing);
        row("accepted, no heartbeat says so", MAV_RESULT_ACCEPTED, kNever, NotConfirmed);
        row("the answer is lost", kNoAnswer, 700, Nothing);
        row("no answer, no heartbeat", kNoAnswer, kNever, NotConfirmed);
        row("refused", MAV_RESULT_TEMPORARILY_REJECTED, kNever, Refused);
        row("denied", MAV_RESULT_DENIED, kNever, Refused);
        if (start != Px4Takeoff && start != ApmGuidedTakeoff) {
            continue;       // the wait is the same function for all, and these cases take seconds
        }
        // The vehicle has the command and is at work (#280). The app waits for the result of any command 5 s after that (#227)
        row("in progress, armed after 4.5 s", MAV_RESULT_IN_PROGRESS, 4500, Nothing);
        row("in progress, no heartbeat says so", MAV_RESULT_IN_PROGRESS, kNever, NotConfirmed);
        row("in progress, then refused", MAV_RESULT_IN_PROGRESS, kNever, Refused, {{2500, MAV_RESULT_FAILED}});
        // From then on there is as much time for the heartbeat as after any other "accepted"
        row("in progress, then accepted, the heartbeat comes late", MAV_RESULT_IN_PROGRESS, 6200, Nothing, {{4000, MAV_RESULT_ACCEPTED}});
        // The screen stands still while the app waits
        row("in progress again and again", MAV_RESULT_IN_PROGRESS, kNever, NotConfirmed,
            {{2000, MAV_RESULT_IN_PROGRESS}, {4000, MAV_RESULT_IN_PROGRESS}, {6000, MAV_RESULT_IN_PROGRESS}, {8000, MAV_RESULT_IN_PROGRESS},
             {10000, MAV_RESULT_IN_PROGRESS}, {12000, MAV_RESULT_IN_PROGRESS}, {14000, MAV_RESULT_IN_PROGRESS}});

        // #287. An "accepted" that comes late after "in progress" has its 3 s for the heartbeat all the same: before, it had what
        // was left of 10 s, and the pilot read "not confirmed" about a vehicle that had armed. The longest wait is 13 s then
        row("in progress for 8 s, then accepted, the heartbeat comes 2.6 s later", MAV_RESULT_IN_PROGRESS, 10600, Nothing,
            {{2000, MAV_RESULT_IN_PROGRESS}, {4000, MAV_RESULT_IN_PROGRESS}, {6000, MAV_RESULT_IN_PROGRESS}, {8000, MAV_RESULT_ACCEPTED}}, 14500);
        // Found in the review of #293 (issues): a limit of 7 s for "in progress" made this one worse than it was
        row("in progress for 8 s, then accepted, armed at once", MAV_RESULT_IN_PROGRESS, 8300, Nothing,
            {{2000, MAV_RESULT_IN_PROGRESS}, {4000, MAV_RESULT_IN_PROGRESS}, {6000, MAV_RESULT_IN_PROGRESS}, {8000, MAV_RESULT_ACCEPTED}});
        // #287. Another ground station arms at the same time: what the vehicle answers to it is not for us
        row("in progress, then another ground station is refused", MAV_RESULT_IN_PROGRESS, kNever, NotConfirmed,
            {{2500, MAV_RESULT_FAILED, kAnother}});
        row("in progress, then another ground station is accepted: no more time for us", MAV_RESULT_IN_PROGRESS, kNever, NotConfirmed,
            {{5000, MAV_RESULT_ACCEPTED, kAnother}}, 7000);
        row("in progress, then \"in progress\" for another ground station: no more time for us", MAV_RESULT_IN_PROGRESS, kNever, NotConfirmed,
            {{4000, MAV_RESULT_IN_PROGRESS, kAnother}}, 7500);
        row("in progress, then refused, and the vehicle says that it is for us", MAV_RESULT_IN_PROGRESS, kNever, Refused,
            {{2500, MAV_RESULT_FAILED, kOurs}});
        row("in progress, then accepted for us, the heartbeat comes late", MAV_RESULT_IN_PROGRESS, 6200, Nothing,
            {{4000, MAV_RESULT_ACCEPTED, kOurs}});
    }
}

void ArmingAnswerTest::_whatIsSaid()
{
    QFETCH(int, start);
    QFETCH(int, answer);
    QFETCH(QList<Later>, later);
    QFETCH(int, armedAfter);
    QFETCH(int, text);
    QFETCH(int, within);
    _answer = answer;
    _later = later;
    _armedAfterMs = armedAfter;
    _connect((start == Px4Mission || start == Px4Takeoff) ? MAV_AUTOPILOT_PX4 : MAV_AUTOPILOT_ARDUPILOTMEGA);
    if (QTest::currentTestFailed()) {
        return;
    }

    const qsizetype before = LogManager::capturedMessages().size();
    QElapsedTimer wait;
    wait.start();
    switch (start) {
    case Px4Takeoff:
        _vehicle->firmwarePlugin()->startTakeoff(_vehicle);
        break;
    case ApmGuidedTakeoff:
        _vehicle->guidedModeTakeoff(10);
        break;
    default:
        _vehicle->firmwarePlugin()->startMission(_vehicle);
        break;
    }
    QVERIFY2(wait.elapsed() < within, qPrintable(QString::number(wait.elapsed())));
    QTest::qWait(300);

    // Never a second time, for whatever reason
    QCOMPARE(_sent(MAV_CMD_COMPONENT_ARM_DISARM), 1);
    QCOMPARE(_vehicle->armed(), armedAfter != kNever);
    const QStringList said = _said(before);
    const QByteArray all = said.join(QStringLiteral("; ")).toUtf8();
    const auto refused = said.filter(QRegularExpression(QStringLiteral("rejected arming|failed to arm")));
    QVERIFY2(refused.count() == (text == Refused ? 1 : 0), all.constData());
    QVERIFY2(said.filter(QStringLiteral("may be armed")).count() == (text == NotConfirmed ? 1 : 0), all.constData());

    // ArduPilot takes off with a command of its own, which goes out only when the vehicle is known to be armed
    if (start == ApmMission) {
        QCOMPARE(_sent(MAV_CMD_MISSION_START), text == Nothing ? 1 : 0);
    } else if (start == ApmGuidedTakeoff) {
        QCOMPARE(_sent(MAV_CMD_NAV_TAKEOFF), text == Nothing ? 1 : 0);
    }
}
