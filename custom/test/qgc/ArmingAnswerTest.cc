#include "ArmingAnswerTest.h"

#include "FirmwarePlugin.h"
#include "LogManager.h"
#include "MockLink.h"
#include "Vehicle.h"

#include <QtCore/QRegularExpression>
#include <QtCore/QTimer>
#include <QtTest/QTest>

UT_REGISTER_TEST(ArmingAnswerTest, TestLabel::Integration, TestLabel::Vehicle)

namespace {

constexpr int kNoAnswer = -1;
constexpr int kNever = -1;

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
    return true;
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
    QTest::addColumn<int>("armedAfter");
    QTest::addColumn<int>("text");

    static constexpr struct { const char *name; Start start; } kStarts[] = {
        {"PX4 mission", Px4Mission}, {"PX4 takeoff", Px4Takeoff}, {"ArduPilot mission", ApmMission}, {"ArduPilot takeoff", ApmGuidedTakeoff},
    };
    for (const auto &[name, start] : kStarts) {
        const auto row = [name, start](const char *what, int answer, int armedAfter, Text text) {
            QTest::addRow("%s: %s", name, what) << int(start) << answer << armedAfter << int(text);
        };
        row("accepted, armed at once", MAV_RESULT_ACCEPTED, 0, Nothing);
        // One heartbeat of PX4 is lost, or the vehicle is slow: they come 1.0 to 1.25 s apart
        row("accepted, the heartbeat comes late", MAV_RESULT_ACCEPTED, 2200, Nothing);
        row("accepted, no heartbeat says so", MAV_RESULT_ACCEPTED, kNever, NotConfirmed);
        row("the answer is lost", kNoAnswer, 700, Nothing);
        row("no answer, no heartbeat", kNoAnswer, kNever, NotConfirmed);
        row("refused", MAV_RESULT_TEMPORARILY_REJECTED, kNever, Refused);
        row("denied", MAV_RESULT_DENIED, kNever, Refused);
    }
}

void ArmingAnswerTest::_whatIsSaid()
{
    QFETCH(int, start);
    QFETCH(int, answer);
    QFETCH(int, armedAfter);
    QFETCH(int, text);
    _answer = answer;
    _armedAfterMs = armedAfter;
    _connect((start == Px4Mission || start == Px4Takeoff) ? MAV_AUTOPILOT_PX4 : MAV_AUTOPILOT_ARDUPILOTMEGA);
    if (QTest::currentTestFailed()) {
        return;
    }

    const qsizetype before = LogManager::capturedMessages().size();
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
