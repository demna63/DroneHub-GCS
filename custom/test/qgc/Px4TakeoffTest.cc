#include "Px4TakeoffTest.h"

#include "Fact.h"
#include "FirmwarePlugin.h"
#include "LogManager.h"
#include "MAVLinkProtocol.h"
#include "MavCommandQueue.h"
#include "MockLink.h"
#include "Vehicle.h"
#include "px4_custom_mode.h"

#include <QtCore/QRegularExpression>
#include <QtCore/QTimer>
#include <QtTest/QTest>

#include <algorithm>

UT_REGISTER_TEST(Px4TakeoffTest, TestLabel::Integration, TestLabel::Vehicle)

namespace {

constexpr int kSetMode = -1;
constexpr int kTakeoff = MAV_CMD_NAV_TAKEOFF;
constexpr int kArm = MAV_CMD_COMPONENT_ARM_DISARM;
constexpr int kPause = MAV_CMD_DO_REPOSITION;

/// No answer: the queue gives up so long after the command at the latest (it looks at the clock every 50 ms)
constexpr int kSilence = MavCommandQueue::kTestAckTimeoutMs + 200;
/// The app waits so long for the mode Takeoff, and as long for the vehicle to be armed
constexpr int kWait = 2000;
/// One try to change the mode. There are three
constexpr int kTry = 1300;
/// The next heartbeat, and what is left for a slow computer
constexpr int kHeartbeat = 1500;
/// So long after a silence the app looks for a takeoff that comes late
constexpr int kWatch = 30000;
/// After the last answer or the last silence: whatever the app still wants to send is out by then
constexpr int kQuiet = kWait + kTry + 700;

} // namespace

void Px4TakeoffTest::init()
{
    VehicleTestManualConnect::init();
    // Said by the simulated vehicle and by the commands that it does not answer, not by what is tested here
    ignoreLogMessage("ComponentInformation.CompInfoGeneral", QtWarningMsg, QRegularExpression("schema validation"));
    ignoreLogMessage("FirmwarePlugin.ParameterMetaData", QtWarningMsg, QRegularExpression("Skipping invalid enum value"));
    ignoreLogMessage("API.QGCApplication.AppMessage", QtDebugMsg, QRegularExpression("showAppMessage"));
    ignoreLogMessage("Vehicle.MavCommandQueue", QtWarningMsg, QRegularExpression("Giving up sending command"));
    ignoreLogMessage("default", QtInfoMsg, QRegularExpression("."));
    _takeoff = {};
    _arm = {};
    _modesToLose = 0;
    _takeoffModeAfterMs = 0;
    _log.clear();
}

void Px4TakeoffTest::cleanup()
{
    if (mockLink()) {
        mockLink()->setCommLost(false);
    }
    VehicleTestManualConnect::cleanup();
}

/// A PX4 on the ground, in Hold. From here on this test stands between the app and the simulated vehicle
void Px4TakeoffTest::_connect()
{
    _connectMockLink(MAV_AUTOPILOT_PX4);
    QVERIFY(_vehicle);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->initialPlanRequestComplete(), 20000);
    QTRY_VERIFY_WITH_TIMEOUT(!qIsNaN(_vehicle->altitudeAMSL()->rawValue().toDouble()), TestTimeout::mediumMs());
    mockLink()->setArmed(false);
    _setModeInVehicle(PX4CustomMode::AUTO_LOITER);
    QTRY_VERIFY_WITH_TIMEOUT(!_vehicle->armed() && _vehicle->flightMode() == _vehicle->pauseFlightMode(), TestTimeout::mediumMs());
    QVERIFY(QObject::disconnect(mockLink(), &MockLink::writeBytesQueuedSignal, nullptr, nullptr));
    (void) connect(mockLink(), &MockLink::writeBytesQueuedSignal, this, &Px4TakeoffTest::_fromTheApp, Qt::QueuedConnection);
    _clock.start();
}

void Px4TakeoffTest::_fromTheApp(const QByteArray &bytes)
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

/// true: MockLink does not get it. What it makes of a takeoff is not what PX4 does
bool Px4TakeoffTest::_handled(const mavlink_message_t &message)
{
    if (message.msgid == MAVLINK_MSG_ID_SET_MODE) {
        _log.append({kSetMode, _clock.elapsed()});
        return _modesToLose-- > 0;
    }
    if (message.msgid != MAVLINK_MSG_ID_COMMAND_LONG) {
        return false;
    }
    const int command = mavlink_msg_command_long_get_command(&message);
    if (command == kPause) {
        _log.append({command, _clock.elapsed()});
        return _modesToLose-- > 0;
    }
    if (command != kTakeoff && command != kArm) {
        return false;
    }
    _log.append({command, _clock.elapsed()});
    const Fate fate = (command == kTakeoff) ? _takeoff : _arm;
    if (!fate.arrives) {
        return true;
    }
    if (fate.result == MAV_RESULT_ACCEPTED) {
        if (command == kArm) {
            mockLink()->setArmed(mavlink_msg_command_long_get_param1(&message) != 0.0f);
        } else {
            // Precise: a coarse timer of 12 s may end 0.6 s too early
            QTimer::singleShot(_takeoffModeAfterMs, Qt::PreciseTimer, this, [this]() { _setModeInVehicle(PX4CustomMode::AUTO_TAKEOFF); });
        }
    }
    if (fate.answered) {
        mockLink()->sendUnexpectedCommandAck(static_cast<MAV_CMD>(command), fate.result);
    }
    return true;
}

void Px4TakeoffTest::_setModeInVehicle(uint32_t mode)
{
    if (!mockLink()) {
        return;
    }
    const uint8_t armed = mockLink()->armed() ? MAV_MODE_FLAG_SAFETY_ARMED : 0;
    mavlink_message_t message{};
    (void) mavlink_msg_set_mode_pack(MAVLinkProtocol::instance()->getSystemId(), MAVLinkProtocol::getComponentId(), &message,
                                     static_cast<uint8_t>(_vehicle->id()), MAV_MODE_FLAG_CUSTOM_MODE_ENABLED | armed, mode);
    uint8_t buffer[MAVLINK_MAX_PACKET_LEN]{};
    const int length = mavlink_msg_to_send_buffer(buffer, &message);
    (void) QMetaObject::invokeMethod(mockLink(), "_writeBytesQueued", Qt::DirectConnection,
                                     Q_ARG(QByteArray, QByteArray(reinterpret_cast<const char*>(buffer), length)));
}

void Px4TakeoffTest::_takeOff()
{
    _vehicle->guidedModeTakeoff(10);
    QTRY_COMPARE_WITH_TIMEOUT(_sent(kTakeoff), 1, TestTimeout::shortMs());
}

QString Px4TakeoffTest::_takeoffMode()
{
    return _vehicle->firmwarePlugin()->takeOffFlightMode();
}

int Px4TakeoffTest::_sent(int command) const
{
    return static_cast<int>(std::count_if(_log.cbegin(), _log.cend(), [command](const auto &entry) { return entry.first == command; }));
}

/// What the user has read after so many messages
QStringList Px4TakeoffTest::_said(qsizetype since) const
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

/// Each time `timer` ends the vehicle says that it is disarmed and in the mode Takeoff
void Px4TakeoffTest::_sayOften(QTimer &timer)
{
    (void) connect(&timer, &QTimer::timeout, this, [this]() {
        mavlink_message_t message{};
        (void) mavlink_msg_heartbeat_pack_chan(static_cast<uint8_t>(_vehicle->id()), MAV_COMP_ID_AUTOPILOT1,
                                               mockLink()->outgoingMavlinkChannel(), &message, MAV_TYPE_QUADROTOR, MAV_AUTOPILOT_PX4,
                                               MAV_MODE_FLAG_CUSTOM_MODE_ENABLED, PX4CustomMode::AUTO_TAKEOFF, MAV_STATE_STANDBY);
        mockLink()->respondWithMavlinkMessage(message);
    });
}

/// When the app has sent it first
qint64 Px4TakeoffTest::_when(int command) const
{
    const auto entry = std::find_if(_log.cbegin(), _log.cend(), [command](const auto &one) { return one.first == command; });
    return (entry == _log.cend()) ? -1 : entry->second;
}

#define CONNECT_AND_TAKE_OFF()          \
    _connect();                         \
    if (!QTest::currentTestFailed()) {  \
        _takeOff();                     \
    }                                   \
    if (QTest::currentTestFailed()) {   \
        return;                         \
    }

/// A takeoff is never sent twice
#define EXPECT_SENT(arms, modes)        \
    QCOMPARE(_sent(kArm), arms);        \
    QCOMPARE(_sent(kSetMode), modes);   \
    QCOMPARE(_sent(kTakeoff), 1)

void Px4TakeoffTest::_allArrives()
{
    CONNECT_AND_TAKE_OFF();
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->armed(), kHeartbeat);
    QTest::qWait(kQuiet);
    EXPECT_SENT(1, 0);
    QCOMPARE(_vehicle->flightMode(), _takeoffMode());
}

/// The vehicle is in the mode Takeoff, so the command has come: the user has confirmed a takeoff and gets it
void Px4TakeoffTest::_answerIsLost()
{
    _takeoff.answered = false;
    CONNECT_AND_TAKE_OFF();
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->armed(), kSilence + kWait + kHeartbeat);
    QTest::qWait(kQuiet);
    EXPECT_SENT(1, 0);
    QCOMPARE(_vehicle->flightMode(), _takeoffMode());
}

void Px4TakeoffTest::_answerIsLostAndTheModeComesLater()
{
    _takeoff.answered = false;
    _takeoffModeAfterMs = kSilence + 300;
    CONNECT_AND_TAKE_OFF();
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->armed(), kSilence + kWait + kHeartbeat);
    QVERIFY(_when(kArm) >= _takeoffModeAfterMs);
    QTest::qWait(kQuiet);
    EXPECT_SENT(1, 0);
}

void Px4TakeoffTest::_commandIsLost()
{
    _takeoff.arrives = false;
    CONNECT_AND_TAKE_OFF();
    QTest::qWait(kSilence + kQuiet);
    EXPECT_SENT(0, 0);
    QCOMPARE(_vehicle->flightMode(), _vehicle->pauseFlightMode());
}

/// The mode says nothing about this command: with which height would it take off? And it must not stay so
void Px4TakeoffTest::_commandIsLostInTheModeTakeoff()
{
    _takeoff.arrives = false;
    _connect();
    if (QTest::currentTestFailed()) {
        return;
    }
    _setModeInVehicle(PX4CustomMode::AUTO_TAKEOFF);
    QTRY_COMPARE_WITH_TIMEOUT(_vehicle->flightMode(), _takeoffMode(), kHeartbeat);
    _takeOff();
    QTRY_COMPARE_WITH_TIMEOUT(_vehicle->flightMode(), _vehicle->pauseFlightMode(), kSilence + kWait + 2 * kHeartbeat);
    QTest::qWait(kQuiet);
    EXPECT_SENT(0, 1);
}

/// Nothing is heard from the vehicle for as long as the app waits. Arming now would come as a surprise
void Px4TakeoffTest::_modeIsSeenTooLate()
{
    _takeoff.answered = false;
    CONNECT_AND_TAKE_OFF();
    mockLink()->setCommLost(true);
    QTest::qWait(kSilence + kWait + 100);
    EXPECT_SENT(0, 0);
    mockLink()->setCommLost(false);
    QTRY_COMPARE_WITH_TIMEOUT(_sent(kSetMode), 1, kHeartbeat);
    QTRY_COMPARE_WITH_TIMEOUT(_vehicle->flightMode(), _vehicle->pauseFlightMode(), kHeartbeat);
    QTest::qWait(kQuiet);
    EXPECT_SENT(0, 1);
}

/// It stays where it is. A takeoff that somebody else starts later is not armed by what is left of this one
void Px4TakeoffTest::_takeoffIsRefused()
{
    _takeoff.result = MAV_RESULT_TEMPORARILY_REJECTED;
    CONNECT_AND_TAKE_OFF();
    QTest::qWait(kQuiet);
    EXPECT_SENT(0, 0);
    _takeoff.result = MAV_RESULT_ACCEPTED;
    _vehicle->sendMavCommand(_vehicle->defaultComponentId(), MAV_CMD_NAV_TAKEOFF, false /* showError */);
    QTRY_COMPARE_WITH_TIMEOUT(_sent(kTakeoff), 2, TestTimeout::shortMs());
    QTest::qWait(kSilence);
    QCOMPARE(_sent(kArm), 0);
}

void Px4TakeoffTest::_armIsLost()
{
    _arm.arrives = false;
    CONNECT_AND_TAKE_OFF();
    QTRY_COMPARE_WITH_TIMEOUT(_sent(kSetMode), 1, 2 * kSilence + kWait + kHeartbeat);
    QTRY_COMPARE_WITH_TIMEOUT(_vehicle->flightMode(), _vehicle->pauseFlightMode(), kHeartbeat);
    QVERIFY(!_vehicle->armed());
    QVERIFY2(_when(kSetMode) - _when(kArm) >= MavCommandQueue::kTestAckTimeoutMs + kWait, "it could still have been armed");
    QTest::qWait(kQuiet);
    EXPECT_SENT(1, 1);
}

/// Hold may come only when the wait is over, not a moment before. A default QTimer ends at round times of the clock, up to 5 % too
/// early or too late: the takeoff begins when it would be too early. The many heartbeats show the end of the wait at once
void Px4TakeoffTest::_theWaitForArmingIsWhole()
{
    _arm.arrives = false;
    _connect();
    QVERIFY(!QTest::currentTestFailed());
    QElapsedTimer clock;
    clock.start();
    QTest::qWait(static_cast<int>(600 - clock.msecsSinceReference() % 500));
    _clock.start();
    _takeOff();
    QVERIFY(!QTest::currentTestFailed());
    QTRY_COMPARE_WITH_TIMEOUT(_sent(kArm), 1, TestTimeout::shortMs());
    QTimer heartbeats;
    _sayOften(heartbeats);
    heartbeats.start(20);
    QTRY_COMPARE_WITH_TIMEOUT(_sent(kSetMode), 1, 2 * kSilence + kWait + kHeartbeat);
    heartbeats.stop();
    const qint64 waited = _when(kSetMode) - _when(kArm);
    QVERIFY2(waited >= MavCommandQueue::kTestAckTimeoutMs + kWait, qPrintable(QStringLiteral("Hold after %1 ms").arg(waited)));
}

void Px4TakeoffTest::_armIsRefused()
{
    _arm.result = MAV_RESULT_TEMPORARILY_REJECTED;
    CONNECT_AND_TAKE_OFF();
    QTRY_COMPARE_WITH_TIMEOUT(_sent(kSetMode), 1, kWait + kHeartbeat);
    QTRY_COMPARE_WITH_TIMEOUT(_vehicle->flightMode(), _vehicle->pauseFlightMode(), kHeartbeat);
    QVERIFY(!_vehicle->armed());
    QTest::qWait(kQuiet);
    EXPECT_SENT(1, 1);
}

/// It is taking off: Hold would stop it
void Px4TakeoffTest::_answerToArmIsLost()
{
    _arm.answered = false;
    CONNECT_AND_TAKE_OFF();
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->armed(), kSilence + kHeartbeat);
    QTest::qWait(kSilence + kQuiet);
    EXPECT_SENT(1, 0);
    QCOMPARE(_vehicle->flightMode(), _takeoffMode());
}

void Px4TakeoffTest::_armedByAnotherBeforeHold()
{
    _arm.arrives = false;
    CONNECT_AND_TAKE_OFF();
    QTRY_COMPARE_WITH_TIMEOUT(_sent(kArm), 1, TestTimeout::shortMs());
    QTest::qWait(kSilence + 300);
    mockLink()->setArmed(true);
    QTest::qWait(kQuiet);
    EXPECT_SENT(1, 0);
    QCOMPARE(_vehicle->flightMode(), _takeoffMode());
}

void Px4TakeoffTest::_anotherModeBeforeHold()
{
    _arm.arrives = false;
    CONNECT_AND_TAKE_OFF();
    QTRY_COMPARE_WITH_TIMEOUT(_sent(kArm), 1, TestTimeout::shortMs());
    QTest::qWait(kSilence + 300);
    _setModeInVehicle(PX4CustomMode::POSCTL_POSCTL);
    const QString before = _vehicle->flightMode();
    QTest::qWait(kQuiet);
    EXPECT_SENT(1, 0);
    QVERIFY(_vehicle->flightMode() != before && _vehicle->flightMode() != _vehicle->pauseFlightMode());
}

/// The user presses Arm at the end of the wait: Hold must not follow this command before its answer
void Px4TakeoffTest::_armedByTheUserBeforeHold()
{
    _arm.arrives = false;
    CONNECT_AND_TAKE_OFF();
    QTRY_COMPARE_WITH_TIMEOUT(_sent(kArm), 1, TestTimeout::shortMs());
    QTest::qWait(MavCommandQueue::kTestAckTimeoutMs + kWait - 100);
    QCOMPARE(_sent(kSetMode), 0);
    QTimer heartbeats;
    _sayOften(heartbeats);      // so many that one comes while the command has no answer yet
    const qint64 last = _clock.elapsed();
    _vehicle->setArmed(true, false /* showError */);
    heartbeats.start(50);
    QTRY_VERIFY_WITH_TIMEOUT(_sent(kSetMode) > 0, kSilence + kHeartbeat);
    heartbeats.stop();
    QVERIFY(_when(kSetMode) - last >= MavCommandQueue::kTestAckTimeoutMs);
}

/// The first Hold is lost. What was right for it can be wrong for the next one
void Px4TakeoffTest::_armedByAnotherBetweenTheTries()
{
    _arm.result = MAV_RESULT_TEMPORARILY_REJECTED;
    _modesToLose = 1;
    CONNECT_AND_TAKE_OFF();
    QTRY_COMPARE_WITH_TIMEOUT(_sent(kSetMode), 1, kWait + kHeartbeat);
    mockLink()->setArmed(true);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->armed(), kTry - 100);
    QTest::qWait(kQuiet);
    EXPECT_SENT(1, 1);
    QCOMPARE(_vehicle->flightMode(), _takeoffMode());
}

void Px4TakeoffTest::_anotherModeBetweenTheTries()
{
    _arm.result = MAV_RESULT_TEMPORARILY_REJECTED;
    _modesToLose = 1;
    CONNECT_AND_TAKE_OFF();
    QTRY_COMPARE_WITH_TIMEOUT(_sent(kSetMode), 1, kWait + kHeartbeat);
    _setModeInVehicle(PX4CustomMode::POSCTL_POSCTL);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->flightMode() != _takeoffMode(), kTry - 100);
    QTest::qWait(kQuiet);
    EXPECT_SENT(1, 1);
    QVERIFY(_vehicle->flightMode() != _vehicle->pauseFlightMode());
}

/// The user must know what the next arming does
void Px4TakeoffTest::_holdIsLost()
{
    _arm.arrives = false;
    _modesToLose = 100;
    CONNECT_AND_TAKE_OFF();
    expectAppMessage(QRegularExpression("in the mode Takeoff.*next arming"));
    QTRY_COMPARE_WITH_TIMEOUT(_sent(kSetMode), 3, kSilence + kWait + 3 * (kTry + kHeartbeat));
    QTest::qWait(kTry + kHeartbeat);
    verifyExpectedLogMessage();
    EXPECT_SENT(1, 3);
}

void Px4TakeoffTest::_whatIsSaidWithLand_data()
{
    QTest::addColumn<bool>("land");         // the user presses Land while the takeoff breaks off
    QTest::addColumn<int>("modesToLose");
    QTest::addColumn<int>("noLand");        // so often "has not changed to the flight mode" is said (#225)
    QTest::addColumn<int>("stillTakeoff");  // and this: the next arming makes it take off
    QTest::newRow("Hold arrives") << false << 0 << 0 << 0;
    QTest::newRow("Hold never arrives") << false << 100 << 0 << 1;
    QTest::newRow("Land arrives") << true << 0 << 0 << 0;
    QTest::newRow("Land arrives with the second try") << true << 1 << 0 << 0;
    QTest::newRow("Land and Hold never arrive") << true << 100 << 1 << 1;
}

/// That a mode has not changed is said only about one that the user wants, and only when it is true: not about Hold, which ends a
/// takeoff that breaks off, and not about a Land that Hold comes together with
void Px4TakeoffTest::_whatIsSaidWithLand()
{
    QFETCH(bool, land);
    QFETCH(int, modesToLose);
    QFETCH(int, noLand);
    QFETCH(int, stillTakeoff);
    _arm.arrives = false;
    _modesToLose = modesToLose;
    CONNECT_AND_TAKE_OFF();
    const qsizetype before = LogManager::capturedMessages().size();
    QTRY_COMPARE_WITH_TIMEOUT(_sent(kArm), 1, TestTimeout::shortMs());
    if (land) {
        QTest::qWait(kSilence + 300);
        _vehicle->guidedModeLand();
    }
    const int tries = (modesToLose == 100) ? 4 : 1;      // three, and the time to say that none has helped
    QTest::qWait(kSilence + kWait + kHeartbeat + tries * (kTry + kHeartbeat));

    const QStringList said = _said(before);
    const QByteArray all = said.join(QStringLiteral("; ")).toUtf8();
    QVERIFY2(said.filter(QStringLiteral("has not changed to the flight mode")).count() == noLand, all.constData());
    QVERIFY2(said.filter(QStringLiteral("next arming makes it take off")).count() == stillTakeoff, all.constData());
    const QString mode = (modesToLose == 100) ? _takeoffMode()
                       : land ? _vehicle->firmwarePlugin()->landFlightMode() : _vehicle->pauseFlightMode();
    QCOMPARE(_vehicle->flightMode(), mode);
    QVERIFY(!_vehicle->armed());
}

void Px4TakeoffTest::_theUserChoosesAnotherMode_data()
{
    QTest::addColumn<int>("chosenAfter");       // ms after the takeoff
    QTest::addColumn<int>("takeoffModeAfter");
    QTest::addColumn<bool>("pause");
    QTest::addColumn<bool>("arrives");
    QTest::newRow("before the answer, lost") << 200 << 0 << false << false;
    QTest::newRow("before the answer, arrives") << 200 << 0 << false << true;
    QTest::newRow("after the silence, lost") << kSilence + 200 << kSilence + 900 << false << false;
    QTest::newRow("Pause, lost") << 200 << 0 << true << false;
}

/// The answer to the takeoff is lost, and the user chooses another mode: this takeoff is not armed any more, whatever becomes of
/// the choice. When it is lost, too, the vehicle must not stay in the mode Takeoff
void Px4TakeoffTest::_theUserChoosesAnotherMode()
{
    QFETCH(int, chosenAfter);
    QFETCH(int, takeoffModeAfter);
    QFETCH(bool, pause);
    QFETCH(bool, arrives);
    _takeoff.answered = false;
    _takeoffModeAfterMs = takeoffModeAfter;
    _modesToLose = arrives ? 0 : 1;     // the app sends the choice of the user once
    CONNECT_AND_TAKE_OFF();
    QTest::qWait(chosenAfter);
    const qint64 chosen = _clock.elapsed();
    const QString position = _vehicle->gotoFlightMode() == _vehicle->pauseFlightMode() ? QStringLiteral("Position") : _vehicle->gotoFlightMode();
    if (pause) {
        _vehicle->pauseVehicle();
    } else {
        QVERIFY(_vehicle->flightModes().contains(position));
        _vehicle->setFlightMode(position);
    }
    QTest::qWait(kSilence + kWait + 2 * kHeartbeat + kQuiet);
    EXPECT_SENT(0, arrives || pause ? 1 : 2);
    QCOMPARE(_vehicle->flightMode(), arrives ? position : _vehicle->pauseFlightMode());
    QVERIFY(!_vehicle->armed());
    if (!arrives) {
        const auto last = std::find_if(_log.crbegin(), _log.crend(), [](const auto &one) { return one.first == kSetMode; });
        QVERIFY2(last->second - chosen >= kWait, "Hold did not wait for the mode that the user has chosen");
    }
}

/// The answer is only late, and comes after the user has chosen another mode
void Px4TakeoffTest::_acceptedAfterTheUserHasChosen()
{
    _takeoff.answered = false;
    _modesToLose = 1;
    CONNECT_AND_TAKE_OFF();
    QTest::qWait(100);
    _vehicle->setFlightMode(QStringLiteral("Position"));
    QTest::qWait(100);
    mockLink()->sendUnexpectedCommandAck(MAV_CMD_NAV_TAKEOFF, MAV_RESULT_ACCEPTED);
    QTRY_COMPARE_WITH_TIMEOUT(_sent(kSetMode), 2, kWait + 2 * kHeartbeat);
    QTRY_COMPARE_WITH_TIMEOUT(_vehicle->flightMode(), _vehicle->pauseFlightMode(), kHeartbeat);
    QTest::qWait(kQuiet);
    EXPECT_SENT(0, 2);
}

/// The user has just read that the vehicle has not answered, and must know that it takes off all the same
void Px4TakeoffTest::_aTakeoffThatGoesOnIsSaid()
{
    _takeoff.answered = false;
    CONNECT_AND_TAKE_OFF();
    const qsizetype before = LogManager::capturedMessages().size();
    QTRY_COMPARE_WITH_TIMEOUT(_sent(kArm), 1, kSilence + kWait + kHeartbeat);
    const QStringList said = _said(before);
    QVERIFY2(said.count() == 2 && said[0].contains(QStringLiteral("did not respond")) && said[1].contains(QStringLiteral("takeoff goes on")),
             qPrintable(said.join(QStringLiteral("; "))));
}

void Px4TakeoffTest::_commandComesLate_data()
{
    QTest::addColumn<int>("late");
    QTest::newRow("4 s") << 4000;
    QTest::newRow("12 s") << 12000;
}

/// The command itself is late: the vehicle goes into the mode Takeoff when nobody expects it any more, and must not stay there
void Px4TakeoffTest::_commandComesLate()
{
    QFETCH(int, late);
    _takeoff.answered = false;
    _takeoffModeAfterMs = late;
    CONNECT_AND_TAKE_OFF();
    QTRY_COMPARE_WITH_TIMEOUT(_sent(kSetMode), 1, late + 2 * kHeartbeat);
    QVERIFY2(_when(kSetMode) >= late, qPrintable(QStringLiteral("Hold after %1 ms").arg(_when(kSetMode))));
    QTRY_COMPARE_WITH_TIMEOUT(_vehicle->flightMode(), _vehicle->pauseFlightMode(), kHeartbeat);
    QTest::qWait(kQuiet);
    EXPECT_SENT(0, 1);
}

/// It was in the mode Takeoff before the command and was sent to Hold. The command comes after that
void Px4TakeoffTest::_commandComesLateAfterHold()
{
    _takeoff.arrives = false;
    _connect();
    if (QTest::currentTestFailed()) {
        return;
    }
    _setModeInVehicle(PX4CustomMode::AUTO_TAKEOFF);
    QTRY_COMPARE_WITH_TIMEOUT(_vehicle->flightMode(), _takeoffMode(), kHeartbeat);
    _takeOff();
    QTRY_COMPARE_WITH_TIMEOUT(_vehicle->flightMode(), _vehicle->pauseFlightMode(), kSilence + kWait + 2 * kHeartbeat);
    QTest::qWait(kQuiet);
    _setModeInVehicle(PX4CustomMode::AUTO_TAKEOFF);
    QTRY_COMPARE_WITH_TIMEOUT(_sent(kSetMode), 2, 2 * kHeartbeat);
    QTRY_COMPARE_WITH_TIMEOUT(_vehicle->flightMode(), _vehicle->pauseFlightMode(), kHeartbeat);
    QTest::qWait(kQuiet);
    EXPECT_SENT(0, 2);
}

/// Not for ever: a takeoff that another ground station begins later is not ours
void Px4TakeoffTest::_takeoffOfAnotherMuchLater()
{
    _takeoff.arrives = false;
    CONNECT_AND_TAKE_OFF();
    QTest::qWait(kSilence + kWatch + kHeartbeat);
    _setModeInVehicle(PX4CustomMode::AUTO_TAKEOFF);
    QTRY_COMPARE_WITH_TIMEOUT(_vehicle->flightMode(), _takeoffMode(), kHeartbeat);
    QTest::qWait(kQuiet);
    EXPECT_SENT(0, 0);
    QCOMPARE(_vehicle->flightMode(), _takeoffMode());
}
