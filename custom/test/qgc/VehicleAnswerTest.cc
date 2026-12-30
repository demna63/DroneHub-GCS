#include "VehicleAnswerTest.h"

#include "Fact.h"
#include "FactMetaData.h"
#include "FirmwarePlugin.h"
#include "LogManager.h"
#include "MAVLinkProtocol.h"
#include "MavCommandQueue.h"
#include "MissionCommandTree.h"
#include "MissionCommandUIInfo.h"
#include "MissionItem.h"
#include "MissionManager.h"
#include "MockLink.h"
#include "ParameterManager.h"
#include "Vehicle.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QScopeGuard>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QTimerEvent>
#include <QtTest/QSignalSpy>

namespace {

/// Finds the timer with which the queue looks at the clock: a member of the queue, seen when it fires
/// Relies on _responseCheckTimer being the only QTimer member of MavCommandQueue: with a second one it could find the
/// wrong timer
class TimerOfTheQueue : public QObject
{
public:
    explicit TimerOfTheQueue(MavCommandQueue *queue) : _queue(queue) {}
    QTimer *timer = nullptr;

protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        const auto at = reinterpret_cast<quintptr>(object);
        const auto begin = reinterpret_cast<quintptr>(_queue);
        if (event->type() == QEvent::Timer && at > begin && at < begin + sizeof(MavCommandQueue)) {
            timer = qobject_cast<QTimer*>(object);
        }
        return false;
    }

private:
    MavCommandQueue *const _queue;
};

} // namespace

void VehicleAnswerTest::init()
{
    VehicleTestManualConnect::init();
    // Said by the simulated vehicle, not by what is tested here
    ignoreLogMessage("ComponentInformation.CompInfoGeneral", QtWarningMsg, QRegularExpression("schema validation"));
    ignoreLogMessage("FirmwarePlugin.ParameterMetaData", QtWarningMsg, QRegularExpression("Skipping invalid enum value"));
    ignoreLogMessage("API.QGCApplication.AppMessage", QtDebugMsg, QRegularExpression("showAppMessage|Mission transfer failed"));
    ignoreLogMessage("default", QtInfoMsg, QRegularExpression("."));
}

/// PX4 1.18 has RCn_REV as int32, the metadata in the app as float. The app uses its own when that of the vehicle
/// does not arrive, and then took every confirmation for the one of another value.
void VehicleAnswerTest::_confirmedInTheTypeOfTheVehicle()
{
    _connectMockLink(MAV_AUTOPILOT_PX4);
    QVERIFY(_vehicle);
    ParameterManager *const manager = _vehicle->parameterManager();
    const QString name = QStringLiteral("COM_DL_LOSS_T");
    Fact *const fact = manager->getParameter(ParameterManager::defaultComponentId, name);
    QCOMPARE(fact->type(), FactMetaData::valueTypeInt32);
    FactMetaData floatMetaData(FactMetaData::valueTypeFloat);
    FactMetaData *const ownMetaData = fact->metaData();
    fact->setMetaData(&floatMetaData);
    // Also when a check below ends the test: the fact outlives floatMetaData
    const auto restoreMetaData = qScopeGuard([fact, ownMetaData]() { fact->setMetaData(ownMetaData); });
    QSignalSpy written(manager, &ParameterManager::_paramSetSuccess);
    QSignalSpy failed(manager, &ParameterManager::_paramSetFailure);

    const int value = fact->rawValue().toInt() + 7;
    fact->forceSetRawValue(value);
    QTRY_VERIFY_WITH_TIMEOUT(!written.isEmpty() || !failed.isEmpty(), 10000);

    QCOMPARE(failed.count(), 0);
    QCOMPARE(written.first().at(1).toString(), name);
    QCOMPARE(fact->rawValue().toInt(), value);
}

/// ArduCopter ends an upload with this answer when an item never arrives (#134)
void VehicleAnswerTest::_cancelledUploadHasAText()
{
    _connectAndWait(MAV_AUTOPILOT_ARDUPILOTMEGA);
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailWriteRequest1ErrorAck, MAV_MISSION_OPERATION_CANCELLED);
    manager->writeMissionItems(_threeItems());
    QTRY_COMPARE_WITH_TIMEOUT(errors.count(), 1, 20000);
    const QString text = errors.first().at(1).toString();
    QVERIFY2(text.contains(QStringLiteral("The vehicle has cancelled the transfer.")), qPrintable(text));
}

void VehicleAnswerTest::_onlyCommandsThatTheVehicleTakes_data()
{
    QTest::addColumn<int>("autopilot");
    QTest::addColumn<bool>("offered");
    QTest::newRow("PX4") << static_cast<int>(MAV_AUTOPILOT_PX4) << false;
    QTest::newRow("ArduPilot") << static_cast<int>(MAV_AUTOPILOT_ARDUPILOTMEGA) << true;
}

/// parse_mavlink_mission_item() of PX4 1.18.0 has neither of the two: the vehicle refuses the whole mission (#138).
/// The Plan view offers what getCommandsForCategory() says. A plan that has them already still shows them by name
void VehicleAnswerTest::_onlyCommandsThatTheVehicleTakes()
{
    QFETCH(int, autopilot);
    QFETCH(bool, offered);
    _connectAndWait(static_cast<MAV_AUTOPILOT>(autopilot));
    MissionCommandTree *const tree = MissionCommandTree::instance();
    QList<int> commands;
    for (const QString &category : tree->categoriesForVehicle(_vehicle)) {
        for (const QVariant &info : tree->getCommandsForCategory(_vehicle, category, true)) {
            commands.append(static_cast<int>(info.value<MissionCommandUIInfo*>()->command()));
        }
    }
    QVERIFY(commands.contains(MAV_CMD_NAV_WAYPOINT));
    if (!offered) {     // what PX4 has for a servo
        QVERIFY(commands.contains(MAV_CMD_DO_SET_ACTUATOR));
    }
    for (const MAV_CMD command : {MAV_CMD_DO_SET_SERVO, MAV_CMD_CONDITION_YAW}) {
        QVERIFY2(commands.contains(command) == offered, qPrintable(tree->rawName(command)));
        QVERIFY(tree->getUIInfo(_vehicle, QGCMAVLink::VehicleClassGeneric, command));
    }
}

void VehicleAnswerTest::_refusedItemHasTheNumberOfThePlan_data()
{
    QTest::addColumn<int>("autopilot");
    QTest::addColumn<int>("refused");
    // The vehicle refuses what it has as item 0. ArduPilot has the home position there, PX4 the first item of the plan.
    QTest::newRow("PX4") << static_cast<int>(MAV_AUTOPILOT_PX4) << 1;
    QTest::newRow("ArduPilot") << static_cast<int>(MAV_AUTOPILOT_ARDUPILOTMEGA) << 0;
}

void VehicleAnswerTest::_refusedItemHasTheNumberOfThePlan()
{
    QFETCH(int, autopilot);
    QFETCH(int, refused);
    _connectMockLink(static_cast<MAV_AUTOPILOT>(autopilot));
    QVERIFY(_vehicle);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->initialPlanRequestComplete(), 20000);
    MissionManager *const manager = _vehicle->missionManager();
    QTRY_VERIFY_WITH_TIMEOUT(!manager->inProgress(), 10000);
    QSignalSpy errors(manager, &MissionManager::error);

    // As the Plan view has them: the home position is number 0
    QList<MissionItem*> items;
    for (int i = 0; i < 3; ++i) {
        items.append(new MissionItem(i, MAV_CMD_NAV_WAYPOINT, MAV_FRAME_GLOBAL_RELATIVE_ALT, 0, 0, 0, 0,
                                     42.66 + i * 0.001, 44.64, 30, true, false, this));
    }
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailWriteRequest1ErrorAck, MAV_MISSION_UNSUPPORTED);
    manager->writeMissionItems(items);
    QTRY_COMPARE_WITH_TIMEOUT(errors.count(), 1, 20000);
    const QString text = errors.first().at(1).toString();
    QVERIFY2(text.contains(QStringLiteral("#%1 ").arg(refused)), qPrintable(text));
}

void VehicleAnswerTest::_connectAndWait(MAV_AUTOPILOT autopilot)
{
    _connectMockLink(autopilot);
    QVERIFY(_vehicle);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->initialPlanRequestComplete(), 20000);
    QTRY_VERIFY_WITH_TIMEOUT(!_vehicle->missionManager()->inProgress(), 10000);
}

/// A MISSION_ACK of the vehicle for the mission, now
void VehicleAnswerTest::_answer(MAV_MISSION_RESULT result)
{
    mavlink_message_t message{};
    (void) mavlink_msg_mission_ack_pack(static_cast<uint8_t>(_vehicle->id()), MAV_COMP_ID_AUTOPILOT1, &message,
                                        MAVLinkProtocol::instance()->getSystemId(), MAVLinkProtocol::getComponentId(),
                                        static_cast<uint8_t>(result), MAV_MISSION_TYPE_MISSION, 0);
    emit _vehicle->mavlinkMessageReceived(message);
}

QList<MissionItem*> VehicleAnswerTest::_items(int count)
{
    QList<MissionItem*> items;
    for (int i = 0; i < count; ++i) {
        items.append(new MissionItem(i, MAV_CMD_NAV_WAYPOINT, MAV_FRAME_GLOBAL_RELATIVE_ALT, 0, 0, 0, 0,
                                     42.66 + i * 0.001, 44.64, 30, true, false, this));
    }
    return items;
}

void VehicleAnswerTest::_errorForARepeatedItemOvertakesTheAnswer_data()
{
    QTest::addColumn<int>("autopilot");
    QTest::newRow("PX4") << static_cast<int>(MAV_AUTOPILOT_PX4);
    QTest::newRow("ArduPilot") << static_cast<int>(MAV_AUTOPILOT_ARDUPILOTMEGA);
}

/// The last item came twice. The vehicle has the mission and says so; the second copy belongs to no upload any more, and
/// it answers that with MAV_MISSION_ERROR. On the way the error can overtake the other answer.
void VehicleAnswerTest::_errorForARepeatedItemOvertakesTheAnswer()
{
    QFETCH(int, autopilot);
    _connectAndWait(static_cast<MAV_AUTOPILOT>(autopilot));
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy sent(manager, &MissionManager::sendComplete);
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailWriteFinalAckNoResponse, MAV_MISSION_ERROR);
    const QList<MissionItem*> items = _threeItems();
    const double last = (items.count() - 1.0) / items.count() - (autopilot == MAV_AUTOPILOT_PX4 ? 1.0 / items.count() : 0);
    // Queued: after the last item has gone
    (void) connect(manager, &MissionManager::progressPctChanged, this, [this, last](double progress) {
        if (progress >= last && progress < 1) {
            _answer(MAV_MISSION_ERROR);
            _answer(MAV_MISSION_ACCEPTED);
        }
    }, Qt::QueuedConnection);
    manager->writeMissionItems(items);
    QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 20000);
    QCOMPARE(sent.first().at(0).toBool(), false);
    QCOMPARE(errors.count(), 0);
}

/// When no other answer comes the error is one
void VehicleAnswerTest::_errorWithoutAnotherAnswer()
{
    _connectAndWait(MAV_AUTOPILOT_ARDUPILOTMEGA);
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy sent(manager, &MissionManager::sendComplete);
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailWriteFinalAckErrorAck, MAV_MISSION_ERROR);
    manager->writeMissionItems(_threeItems());
    QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 20000);
    QCOMPARE(sent.first().at(0).toBool(), true);
    QCOMPARE(errors.count(), 1);
    QCOMPARE(errors.first().at(0).toInt(), static_cast<int>(PlanManager::VehicleAckError));
}

/// Of the upload before: it says nothing about the items that have not gone yet
void VehicleAnswerTest::_oldAcceptedIsNoAnswerToAnUpload()
{
    _connectAndWait(MAV_AUTOPILOT_PX4);
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy sent(manager, &MissionManager::sendComplete);
    manager->writeMissionItems(_threeItems());
    _answer(MAV_MISSION_ACCEPTED);
    QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 20000);
    QCOMPARE(sent.first().at(0).toBool(), false);
    QCOMPARE(errors.count(), 0);
    QCOMPARE(manager->missionItems().count(), 2); // PX4 does not get the home position
}

void VehicleAnswerTest::_oldAcceptedIsNoAnswerToADownload()
{
    _connectAndWait(MAV_AUTOPILOT_PX4);
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy sent(manager, &MissionManager::sendComplete);
    manager->writeMissionItems(_threeItems());
    QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 20000);

    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy loaded(manager, &MissionManager::newMissionItemsAvailable);
    manager->loadFromVehicle();
    _answer(MAV_MISSION_ACCEPTED);
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 20000);
    QCOMPARE(errors.count(), 0);
    QCOMPARE(manager->missionItems().count(), 2); // PX4 does not get the home position
}

/// PX4 ends a download when an old request comes behind two newer ones. Nothing is wrong with the mission: read it again
void VehicleAnswerTest::_downloadThatTheVehicleBreaksOff()
{
    _connectAndWait(MAV_AUTOPILOT_PX4);
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy sent(manager, &MissionManager::sendComplete);
    manager->writeMissionItems(_threeItems());
    QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 20000);

    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy loaded(manager, &MissionManager::newMissionItemsAvailable);
    bool brokenOff = false;
    // In the middle: after the first item, when the app waits for the second one
    (void) connect(manager, &MissionManager::progressPctChanged, this, [this, manager, &brokenOff](double progress) {
        if (!brokenOff && progress < 1 && manager->inProgress()) {
            brokenOff = true;
            _answer(MAV_MISSION_ERROR);
        }
    }, Qt::QueuedConnection);
    manager->loadFromVehicle();
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 20000);
    QVERIFY(brokenOff);
    QCOMPARE(errors.count(), 0);
    QCOMPARE(manager->missionItems().count(), 2); // PX4 does not get the home position
    for (int i = 0; i < 2; ++i) {
        QCOMPARE(manager->missionItems().at(i)->sequenceNumber(), i);
    }
}

/// The error comes before MISSION_COUNT, then one item and nothing more. The item says that the vehicle goes on, so the
/// error was an old one: the app asks for the next item again, not for the list, and then says that the download has failed.
void VehicleAnswerTest::_breakOffOvertakesTheCount()
{
    _connectAndUpload();
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy loaded(manager, &MissionManager::newMissionItemsAvailable);
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailReadRequest1NoResponse, MAV_MISSION_ERROR);
    QElapsedTimer time;
    time.start();
    manager->loadFromVehicle();
    _answer(MAV_MISSION_ERROR);
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 20000);
    const qint64 took = time.elapsed();
    QCOMPARE(errors.count(), 1);
    QCOMPARE(errors.first().at(0).toInt(), static_cast<int>(PlanManager::MaxRetryExceeded));
    QCOMPARE(manager->missionItems().count(), 0);
    QCOMPARE(mockLink()->receivedMissionRequestListCount(MAV_MISSION_TYPE_MISSION), 1);
    // Item 0 once; item 1 once and then the retries, of which the app makes one more than _maxRetryCount
    QCOMPARE(mockLink()->receivedMavlinkMessageCount(MAVLINK_MSG_ID_MISSION_REQUEST_INT), 1 + 1 + PlanManager::_maxRetryCount + 1);
    QVERIFY2(took < PlanManager::kTestAckTimeoutMs * PlanManager::_maxRetryCount, qPrintable(QString::number(took)));
}

/// The error comes before MISSION_COUNT and no item at all: PX4 has ended the transfer. The app asks for the list again
void VehicleAnswerTest::_breakOffBeforeTheFirstItem()
{
    _connectAndWait(MAV_AUTOPILOT_PX4);
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy sent(manager, &MissionManager::sendComplete);
    manager->writeMissionItems(_threeItems());
    QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 20000);

    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy loaded(manager, &MissionManager::newMissionItemsAvailable);
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailReadRequest0NoResponse, MAV_MISSION_ERROR);
    // It answers again when the app has asked for the list again
    mockLink()->clearReceivedMavlinkMessageCounts();
    QTimer listAskedAgain;
    (void) connect(&listAskedAgain, &QTimer::timeout, this, [this]() {
        if (mockLink()->receivedMissionRequestListCount(MAV_MISSION_TYPE_MISSION) == 2) {
            mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailNone, MAV_MISSION_ERROR);
        }
    });
    listAskedAgain.start(1);
    manager->loadFromVehicle();
    _answer(MAV_MISSION_ERROR);
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 20000);
    QCOMPARE(errors.count(), 0);
    QCOMPARE(mockLink()->receivedMissionRequestListCount(MAV_MISSION_TYPE_MISSION), 2);
    QCOMPARE(manager->missionItems().count(), 2); // PX4 does not get the home position
}

/// The command goes out, and in the same event the app is busy for longer than it waits for the answer. So it is when the
/// first vehicle comes: its commands are sent, then the Fly view is made.
/// Which comes first then, the timer of the queue or the answer, is up to the event loop, and that is another one on each
/// OS. The worst order is made here: the timer comes while the answer still waits
void VehicleAnswerTest::_sendAndBeBusy(MAV_CMD command)
{
    MavCommandQueue *const queue = _vehicle->findChild<MavCommandQueue*>(Qt::FindDirectChildrenOnly);
    QVERIFY(queue);
    TimerOfTheQueue finder(queue);
    qApp->installEventFilter(&finder);
    QTRY_VERIFY_WITH_TIMEOUT(finder.timer, TestTimeout::mediumMs());
    qApp->removeEventFilter(&finder);

    (void) QMetaObject::invokeMethod(this, [this, command, timer = finder.timer]() {
        _vehicle->sendMavCommand(MAV_COMP_ID_AUTOPILOT1, command, false /* showError */);
        QThread::msleep(MavCommandQueue::kTestAckTimeoutMs + 200);
        QTimerEvent event(timer->timerId());
        (void) QCoreApplication::sendEvent(timer, &event);
    }, Qt::QueuedConnection);
}

/// The answer was there, but the app looked at the clock first and said that the vehicle does not respond
void VehicleAnswerTest::_answerThatWaitsInTheAppIsNoSilence()
{
    _connectAndWait(MAV_AUTOPILOT_ARDUPILOTMEGA);
    QSignalSpy results(_vehicle, &Vehicle::mavCommandResult);
    _sendAndBeBusy(MAV_CMD_COMPONENT_ARM_DISARM);
    if (QTest::currentTestFailed()) {
        return;
    }
    QTRY_COMPARE_WITH_TIMEOUT(results.count(), 1, TestTimeout::mediumMs());
    QCOMPARE(results.first().at(2).toInt(), static_cast<int>(MAV_CMD_COMPONENT_ARM_DISARM));
    QCOMPARE(results.first().at(4).toInt(), static_cast<int>(MavCommandQueue::MavCmdResultCommandResultOnly));
    QCOMPARE(results.first().at(3).toInt(), static_cast<int>(MAV_RESULT_ACCEPTED));
}

void VehicleAnswerTest::_silenceAfterTheAppWasBusyStillEnds()
{
    ignoreLogMessage("Vehicle.MavCommandQueue", QtWarningMsg, QRegularExpression("Giving up sending command"));
    _connectAndWait(MAV_AUTOPILOT_ARDUPILOTMEGA);
    QSignalSpy results(_vehicle, &Vehicle::mavCommandResult);
    _sendAndBeBusy(MockLink::MAV_CMD_MOCKLINK_NO_RESPONSE_NO_RETRY);
    if (QTest::currentTestFailed()) {
        return;
    }
    QTRY_COMPARE_WITH_TIMEOUT(results.count(), 1, MavCommandQueue::kTestMaxWaitMs);
    QCOMPARE(results.first().at(4).toInt(), static_cast<int>(MavCommandQueue::MavCmdResultFailureNoResponseToCommand));
}

/// PX4 with the items of _items(count) without the first one, the home position
void VehicleAnswerTest::_connectAndUpload(int count)
{
    _connectAndWait(MAV_AUTOPILOT_PX4);
    QSignalSpy sent(_vehicle->missionManager(), &MissionManager::sendComplete);
    _vehicle->missionManager()->writeMissionItems(_items(count));
    QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 20000);
    QCOMPARE(sent.first().at(0).toBool(), false);
    mockLink()->clearReceivedMavlinkMessageCounts();
}

/// MISSION_COUNT of the vehicle for the mission, now
void VehicleAnswerTest::_count(int count)
{
    mavlink_message_t message{};
    (void) mavlink_msg_mission_count_pack(static_cast<uint8_t>(_vehicle->id()), MAV_COMP_ID_AUTOPILOT1, &message,
                                          MAVLinkProtocol::instance()->getSystemId(), MAVLinkProtocol::getComponentId(),
                                          static_cast<uint16_t>(count), MAV_MISSION_TYPE_MISSION, 0);
    emit _vehicle->mavlinkMessageReceived(message);
}

/// The vehicle has broken off, and the app waits a moment before it asks for the list again. A second copy of the old
/// MISSION_COUNT comes in this moment: it must not start a download with what is left of the one before.
void VehicleAnswerTest::_repeatedCountBeforeTheListIsReadAgain()
{
    _connectAndUpload();
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy loaded(manager, &MissionManager::newMissionItemsAvailable);
    bool brokenOff = false;
    (void) connect(manager, &MissionManager::progressPctChanged, this, [this, manager, &brokenOff](double progress) {
        if (!brokenOff && progress < 1 && manager->inProgress()) {
            brokenOff = true;
            _answer(MAV_MISSION_ERROR);
            _count(2);
        }
    }, Qt::QueuedConnection);
    manager->loadFromVehicle();
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 20000);
    QVERIFY(brokenOff);
    QCOMPARE(errors.count(), 0);
    QCOMPARE(mockLink()->receivedMissionRequestListCount(MAV_MISSION_TYPE_MISSION), 2);
    QCOMPARE(manager->missionItems().count(), 2);
    for (int i = 0; i < 2; ++i) {
        QCOMPARE(manager->missionItems().at(i)->sequenceNumber(), i);
    }
}

/// An error of the transfer before comes first, then the download goes on as always. When an item is lost later, only this
/// item is asked for again and not the whole list.
void VehicleAnswerTest::_oldErrorBeforeTheFirstItem()
{
    _connectAndUpload();
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy loaded(manager, &MissionManager::newMissionItemsAvailable);
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailReadRequest1FirstResponse, MAV_MISSION_ERROR);
    manager->loadFromVehicle();
    _answer(MAV_MISSION_ERROR);
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 20000);
    QCOMPARE(errors.count(), 0);
    QCOMPARE(manager->missionItems().count(), 2);
    QCOMPARE(mockLink()->receivedMissionRequestListCount(MAV_MISSION_TYPE_MISSION), 1);
}

/// An error that comes at the same item three times in a row (PlanManager::_maxBrokenOffInARow) is no accident of the link.
/// Two can be one on a bad link (#217)
void VehicleAnswerTest::_downloadThatIsRefusedAtOneItem()
{
    _connectAndUpload();
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy loaded(manager, &MissionManager::newMissionItemsAvailable);
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailReadRequest1ErrorAck, MAV_MISSION_ERROR);
    manager->loadFromVehicle();
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 20000);
    QCOMPARE(errors.count(), 1);
    QCOMPARE(errors.first().at(0).toInt(), static_cast<int>(PlanManager::VehicleAckError));
    QCOMPARE(manager->missionItems().count(), 0);
    QCOMPARE(mockLink()->receivedMissionRequestListCount(MAV_MISSION_TYPE_MISSION), 3);
}

/// Reads the mission from the vehicle, which breaks off each time after an item of `after`: the first attempt after the first
/// one, and so on. The app waits for the next item then. `then` comes with the last of these breaks, before the next attempt
void VehicleAnswerTest::_loadBrokenOff(QList<int> &after, const std::function<void()> &then)
{
    MissionManager *const manager = _vehicle->missionManager();
    const int count = manager->missionItems().count();
    QSignalSpy loaded(manager, &MissionManager::newMissionItemsAvailable);
    QObject context;
    (void) connect(manager, &MissionManager::progressPctChanged, &context, [this, manager, count, &after, then](double progress) {
        if (!after.isEmpty() && manager->inProgress() && qRound(progress * count) == after.first()) {
            after.removeFirst();
            _answer(MAV_MISSION_ERROR);
            if (after.isEmpty() && then) {
                then();
            }
        }
    }, Qt::QueuedConnection);
    manager->loadFromVehicle();
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 20000);
}

/// Two accidents in a row at the same item. The vehicle has sent this item in an attempt before, so it does not refuse it
void VehicleAnswerTest::_downloadThatIsBrokenOffTwiceAtAnItemThatCameBefore()
{
    _connectAndUpload(6);
    MissionManager *const manager = _vehicle->missionManager();
    QCOMPARE(manager->missionItems().count(), 5);   // PX4 does not get the home position
    QSignalSpy errors(manager, &MissionManager::error);
    QList<int> after{3, 1, 1};
    _loadBrokenOff(after);
    if (QTest::currentTestFailed()) {
        return;
    }
    QVERIFY(after.isEmpty());
    QCOMPARE(errors.count(), 0);
    QCOMPARE(mockLink()->receivedMissionRequestListCount(MAV_MISSION_TYPE_MISSION), 4);
    QCOMPARE(manager->missionItems().count(), 5);
    for (int i = 0; i < 5; ++i) {
        QCOMPARE(manager->missionItems().at(i)->sequenceNumber(), i);
    }
}

/// Two accidents in a row at the same item, which the vehicle has not sent in any attempt (#217): as a PX4 that got an old
/// request late, it says nothing more until the list is asked for again. The third attempt brings the whole plan
void VehicleAnswerTest::_downloadThatIsBrokenOffTwiceAtAnItemThatNeverCame()
{
    _connectAndUpload(6);
    MissionManager *const manager = _vehicle->missionManager();
    QCOMPARE(manager->missionItems().count(), 5);   // PX4 does not get the home position
    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy loaded(manager, &MissionManager::newMissionItemsAvailable);
    // Item 1 does not come in the first two attempts
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailReadRequest1NoResponse, MAV_MISSION_ERROR);
    QTimer thirdList;
    (void) connect(&thirdList, &QTimer::timeout, this, [this]() {
        if (mockLink()->receivedMissionRequestListCount(MAV_MISSION_TYPE_MISSION) == 3) {
            mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailNone, MAV_MISSION_ERROR);
        }
    });
    thirdList.start(1);
    // The break comes when item 0 has come and the app waits for item 1. Not by the progress: that is 0 before item 0, too
    int breaks = 0;
    QObject context;
    (void) connect(_vehicle, &Vehicle::mavlinkMessageReceived, &context, [this, &breaks](const mavlink_message_t &message) {
        if (breaks < 2 && message.msgid == MAVLINK_MSG_ID_MISSION_ITEM_INT && mavlink_msg_mission_item_int_get_seq(&message) == 0
                && mavlink_msg_mission_item_int_get_mission_type(&message) == MAV_MISSION_TYPE_MISSION) {
            breaks++;
            _answer(MAV_MISSION_ERROR);
        }
    }, Qt::QueuedConnection);
    manager->loadFromVehicle();
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 20000);
    QCOMPARE(breaks, 2);
    QCOMPARE(errors.count(), 0);
    QCOMPARE(mockLink()->receivedMissionRequestListCount(MAV_MISSION_TYPE_MISSION), 3);
    QCOMPARE(manager->missionItems().count(), 5);
    for (int i = 0; i < 5; ++i) {
        QCOMPARE(manager->missionItems().at(i)->sequenceNumber(), i);
    }
}

/// The same without an end: the app does not go on for ever
void VehicleAnswerTest::_downloadThatIsAlwaysBrokenOff()
{
    _connectAndUpload(6);
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    QList<int> after(PlanManager::_maxReadRestartCount + 5, 1);
    after.first() = 3;
    _loadBrokenOff(after);
    if (QTest::currentTestFailed()) {
        return;
    }
    QCOMPARE(errors.count(), 1);
    QCOMPARE(errors.first().at(0).toInt(), static_cast<int>(PlanManager::VehicleAckError));
    QCOMPARE(manager->missionItems().count(), 0);
    QCOMPARE(mockLink()->receivedMissionRequestListCount(MAV_MISSION_TYPE_MISSION), 1 + PlanManager::_maxReadRestartCount);
}

void VehicleAnswerTest::_downloadOfAnotherPlanThatIsRefusedAtOneItem_data()
{
    QTest::addColumn<int>("after");     // the last item that came of the plan before
    QTest::newRow("the item came before") << 3;
    QTest::newRow("the plan before was broken off at this item") << 0;
}

/// Another plan is in the vehicle after the first attempt, with one item more, and it refuses item 1 of it. That item 1 of the
/// plan before had come, or was the place of a break, says nothing about this one: three errors are a refusal, as always
void VehicleAnswerTest::_downloadOfAnotherPlanThatIsRefusedAtOneItem()
{
    QFETCH(int, after);
    _connectAndUpload(6);
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    QList<int> counts;
    (void) connect(_vehicle, &Vehicle::mavlinkMessageReceived, this, [&counts](const mavlink_message_t &message) {
        if (message.msgid == MAVLINK_MSG_ID_MISSION_COUNT && mavlink_msg_mission_count_get_mission_type(&message) == MAV_MISSION_TYPE_MISSION) {
            counts.append(mavlink_msg_mission_count_get_count(&message));
        }
    });
    QList<int> breaks{after};
    _loadBrokenOff(breaks, [this]() {
        _replaceInVehicle(5, MAV_CMD_NAV_WAYPOINT, MAV_FRAME_GLOBAL_RELATIVE_ALT_INT, 0, 42.67, 30);
        mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailReadRequest1ErrorAck, MAV_MISSION_ERROR);
    });
    if (QTest::currentTestFailed()) {
        return;
    }
    QCOMPARE(errors.count(), 1);
    QCOMPARE(errors.first().at(0).toInt(), static_cast<int>(PlanManager::VehicleAckError));
    QCOMPARE(manager->missionItems().count(), 0);
    QCOMPARE(counts, QList<int>({5, 6, 6, 6}));
}

/// The vehicle answers each MISSION_REQUEST_LIST with an error. The app says so after two of them: 3 s, not 10 s.
void VehicleAnswerTest::_downloadThatIsRefusedAtTheList()
{
    _connectAndUpload();
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy loaded(manager, &MissionManager::newMissionItemsAvailable);
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailReadRequestListNoResponse, MAV_MISSION_ERROR);
    QTimer refusal;
    (void) connect(&refusal, &QTimer::timeout, this, [this]() { _answer(MAV_MISSION_ERROR); });
    refusal.start(5);
    QElapsedTimer time;
    time.start();
    manager->loadFromVehicle();
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 20000);
    const qint64 took = time.elapsed();
    refusal.stop();
    QCOMPARE(errors.count(), 1);
    QCOMPARE(errors.first().at(0).toInt(), static_cast<int>(PlanManager::VehicleAckError));
    // Without the limit it is one timeout more than the retries
    QVERIFY2(took < PlanManager::kTestAckTimeoutMs * PlanManager::_maxRetryCount, qPrintable(QString::number(took)));
}

/// The same for an upload that the vehicle does not want: an error for each MISSION_COUNT
void VehicleAnswerTest::_uploadThatIsRefusedAtTheCount()
{
    _connectAndWait(MAV_AUTOPILOT_PX4);
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy sent(manager, &MissionManager::sendComplete);
    int refusals = 0;
    (void) connect(_vehicle, &Vehicle::mavlinkMessageReceived, this, [&refusals](const mavlink_message_t &message) {
        refusals += message.msgid == MAVLINK_MSG_ID_MISSION_ACK;
    });
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailWriteRequest0ErrorAck, MAV_MISSION_ERROR);
    QElapsedTimer time;
    time.start();
    manager->writeMissionItems(_threeItems());
    QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 20000);
    const qint64 took = time.elapsed();
    QCOMPARE(sent.first().at(0).toBool(), true);
    QCOMPARE(errors.count(), 1);
    QCOMPARE(errors.first().at(0).toInt(), static_cast<int>(PlanManager::VehicleAckError));
    QCOMPARE(refusals, 2);
    QVERIFY2(took < PlanManager::kTestAckTimeoutMs * PlanManager::_maxRetryCount, qPrintable(QString::number(took)));
}

/// The vehicle has taken one item and refuses the plan then: one timeout, no second attempt
void VehicleAnswerTest::_uploadThatIsRefusedInTheMiddle()
{
    _connectAndWait(MAV_AUTOPILOT_PX4);
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy sent(manager, &MissionManager::sendComplete);
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailWriteRequest1ErrorAck, MAV_MISSION_ERROR);
    QElapsedTimer time;
    time.start();
    manager->writeMissionItems(_threeItems());
    QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 20000);
    const qint64 took = time.elapsed();
    QCOMPARE(sent.first().at(0).toBool(), true);
    QCOMPARE(errors.count(), 1);
    QCOMPARE(errors.first().at(0).toInt(), static_cast<int>(PlanManager::VehicleAckError));
    QVERIFY2(took < PlanManager::kTestAckTimeoutMs * PlanManager::_maxRetryCount, qPrintable(QString::number(took)));
}

/// `then` runs once, when the vehicle has all items of an upload and the app still waits for the last answer: well before
/// kTestAckTimeoutMs is over
void VehicleAnswerTest::_whenAllHasArrived(int items, const std::function<void()> &then)
{
    auto *const poll = new QTimer(this);
    (void) connect(poll, &QTimer::timeout, this, [this, poll, items, then]() {
        if (mockLink()->receivedMavlinkMessageCount(MAVLINK_MSG_ID_MISSION_ITEM_INT) >= items) {
            poll->stop();
            poll->deleteLater();
            // The simulated vehicle counts a message before it has dealt with it, in a thread of its own
            QTimer::singleShot(PlanManager::kTestAckTimeoutMs / 3, Qt::PreciseTimer, this, then);
        }
    });
    poll->start(1);
}

void VehicleAnswerTest::_lastAnswerIsLost_data()
{
    QTest::addColumn<int>("autopilot");
    QTest::addColumn<int>("items");
    QTest::newRow("PX4") << static_cast<int>(MAV_AUTOPILOT_PX4) << 2; // PX4 does not get the home position
    QTest::newRow("ArduPilot") << static_cast<int>(MAV_AUTOPILOT_ARDUPILOTMEGA) << 3;
}

/// The vehicle has the whole mission, only its MISSION_ACK is lost: the app reads the mission back and does not say that
/// the upload has failed
void VehicleAnswerTest::_lastAnswerIsLost()
{
    QFETCH(int, autopilot);
    QFETCH(int, items);
    _connectAndWait(static_cast<MAV_AUTOPILOT>(autopilot));
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy sent(manager, &MissionManager::sendComplete);
    QSignalSpy loaded(manager, &MissionManager::newMissionItemsAvailable);
    mockLink()->clearReceivedMavlinkMessageCounts();
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailWriteFinalAckNoResponse, MAV_MISSION_ERROR);
    manager->writeMissionItems(_threeItems());
    QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 20000);
    QCOMPARE(errors.count(), 0);
    QCOMPARE(sent.first().at(0).toBool(), false);
    QCOMPARE(manager->missionItems().count(), items);
    QCOMPARE(mockLink()->receivedMissionRequestListCount(MAV_MISSION_TYPE_MISSION), 1);
    QCOMPARE(mockLink()->receivedMavlinkMessageCount(MAVLINK_MSG_ID_MISSION_REQUEST_INT), items);
    QCOMPARE(loaded.count(), 0); // The user has not asked for a download
}

void VehicleAnswerTest::_lastAnswerIsLostAndTheVehicleHasOther_data()
{
    QTest::addColumn<bool>("sameNumber");
    QTest::newRow("nothing") << false;
    QTest::newRow("as many other items") << true;
}

/// No answer, and what is read back is not what was sent
void VehicleAnswerTest::_lastAnswerIsLostAndTheVehicleHasOther()
{
    QFETCH(bool, sameNumber);
    _connectAndWait(MAV_AUTOPILOT_PX4);
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy sent(manager, &MissionManager::sendComplete);
    mockLink()->clearReceivedMavlinkMessageCounts();
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailWriteFinalAckNoResponse, MAV_MISSION_ERROR);
    QList<MissionItem*> items = _threeItems();
    items.append(new MissionItem(3, MAV_CMD_NAV_WAYPOINT, MAV_FRAME_GLOBAL_RELATIVE_ALT, 0, 0, 0, 0,
                                 42.67, 44.65, 30, true, false, this));
    _whenAllHasArrived(items.count() - 1, [this, sameNumber]() {
        mockLink()->resetMissionItemHandler();
        if (sameNumber) {
            mockLink()->loadSimpleMultirotorMission();  // 3 items
        }
    });
    manager->writeMissionItems(items);
    QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 20000);
    QCOMPARE(sent.first().at(0).toBool(), true);
    QCOMPARE(errors.count(), 1);
    const QString text = errors.first().at(1).toString();
    QVERIFY2(text.contains(QStringLiteral("does not have exactly the plan")), qPrintable(text));
}

/// No answer to anything any more: the app does not know, and says that and not that the vehicle does not have it
void VehicleAnswerTest::_lastAnswerIsLostAndNothingCanBeRead()
{
    _connectAndWait(MAV_AUTOPILOT_PX4);
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy sent(manager, &MissionManager::sendComplete);
    mockLink()->clearReceivedMavlinkMessageCounts();
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailWriteFinalAckNoResponse, MAV_MISSION_ERROR);
    _whenAllHasArrived(2, [this]() {
        mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailReadRequestListNoResponse, MAV_MISSION_ERROR);
    });
    manager->writeMissionItems(_threeItems());
    QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 20000);
    QCOMPARE(sent.first().at(0).toBool(), true);
    QCOMPARE(errors.count(), 1);
    const QString text = errors.first().at(1).toString();
    QVERIFY2(text.contains(QStringLiteral("may have it or not")), qPrintable(text));
}

/// The simulated vehicle keeps the last item that it gets for a number
void VehicleAnswerTest::_replaceInVehicle(int seq, int command, int frame, float param1, double lat, float alt)
{
    mavlink_message_t message{};
    (void) mavlink_msg_mission_item_int_pack(MAVLinkProtocol::instance()->getSystemId(), MAVLinkProtocol::getComponentId(), &message,
                                             static_cast<uint8_t>(_vehicle->id()), MAV_COMP_ID_AUTOPILOT1, static_cast<uint16_t>(seq),
                                             static_cast<uint8_t>(frame), static_cast<uint16_t>(command), 0, 1, param1, 0, 0, 0,
                                             qRound(lat * 1e7), qRound(44.64 * 1e7), alt, MAV_MISSION_TYPE_MISSION);
    uint8_t buffer[MAVLINK_MAX_PACKET_LEN];
    const uint16_t length = mavlink_msg_to_send_buffer(buffer, &message);
    mockLink()->writeBytesThreadSafe(reinterpret_cast<const char*>(buffer), length);
}

void VehicleAnswerTest::_lastAnswerIsLostAndOneItemDiffers_data()
{
    QTest::addColumn<int>("command");
    QTest::addColumn<int>("frame");
    QTest::addColumn<float>("param1");
    QTest::addColumn<double>("lat");
    QTest::addColumn<float>("alt");
    QTest::addColumn<bool>("error");
    const int waypoint = MAV_CMD_NAV_WAYPOINT;
    const int relative = MAV_FRAME_GLOBAL_RELATIVE_ALT_INT;
    QTest::newRow("the same") << waypoint << relative << 0.f << 42.662 << 30.f << false;
    QTest::newRow("command") << static_cast<int>(MAV_CMD_NAV_LAND) << relative << 0.f << 42.662 << 30.f << true;
    QTest::newRow("frame") << waypoint << static_cast<int>(MAV_FRAME_GLOBAL_INT) << 0.f << 42.662 << 30.f << true;
    QTest::newRow("parameter") << waypoint << relative << 5.f << 42.662 << 30.f << true;
    QTest::newRow("place") << waypoint << relative << 0.f << 42.6621 << 30.f << true;
    QTest::newRow("altitude") << waypoint << relative << 0.f << 42.662 << 31.f << true;
}

/// No answer, and one item in the vehicle is not the one that was sent: for example the last one of the plan before
void VehicleAnswerTest::_lastAnswerIsLostAndOneItemDiffers()
{
    QFETCH(int, command);
    QFETCH(int, frame);
    QFETCH(float, param1);
    QFETCH(double, lat);
    QFETCH(float, alt);
    QFETCH(bool, error);
    _connectAndWait(MAV_AUTOPILOT_PX4);
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy sent(manager, &MissionManager::sendComplete);
    mockLink()->clearReceivedMavlinkMessageCounts();
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailWriteFinalAckNoResponse, MAV_MISSION_ERROR);
    _whenAllHasArrived(2, [this, command, frame, param1, lat, alt]() { _replaceInVehicle(1, command, frame, param1, lat, alt); });
    manager->writeMissionItems(_threeItems());
    QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 20000);
    QCOMPARE(sent.first().at(0).toBool(), error);
    QCOMPARE(errors.count(), error ? 1 : 0);
}

/// FailWriteFinalAckNoResponse of MissionManagerTest may succeed only when the plan was read back and is the same. These two
/// must be errors with and without the read back
void VehicleAnswerTest::_noAnswerAndNoReadBackFails()
{
    _connectAndWait(MAV_AUTOPILOT_PX4);
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy sent(manager, &MissionManager::sendComplete);
    mockLink()->clearReceivedMavlinkMessageCounts();
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailWriteFinalAckNoResponse, MAV_MISSION_ERROR);
    _whenAllHasArrived(2, [this]() {
        mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailReadRequestListNoResponse, MAV_MISSION_ERROR);
    });
    manager->writeMissionItems(_threeItems());
    QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 20000);
    QCOMPARE(sent.first().at(0).toBool(), true);
    QCOMPARE(errors.count(), 1);
}

void VehicleAnswerTest::_noAnswerAndAnotherPlanFails()
{
    _connectAndWait(MAV_AUTOPILOT_PX4);
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy sent(manager, &MissionManager::sendComplete);
    mockLink()->clearReceivedMavlinkMessageCounts();
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailWriteFinalAckNoResponse, MAV_MISSION_ERROR);
    _whenAllHasArrived(2, [this]() { _replaceInVehicle(1, MAV_CMD_NAV_WAYPOINT, MAV_FRAME_GLOBAL_RELATIVE_ALT_INT, 0, 42.7, 60); });
    manager->writeMissionItems(_threeItems());
    QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 20000);
    QCOMPARE(sent.first().at(0).toBool(), true);
    QCOMPARE(errors.count(), 1);
}

/// MISSION_REQUEST_INT of the vehicle for the mission, now
void VehicleAnswerTest::_request(int seq)
{
    mavlink_message_t message{};
    (void) mavlink_msg_mission_request_int_pack(static_cast<uint8_t>(_vehicle->id()), MAV_COMP_ID_AUTOPILOT1, &message,
                                                MAVLinkProtocol::instance()->getSystemId(), MAVLinkProtocol::getComponentId(),
                                                static_cast<uint16_t>(seq), MAV_MISSION_TYPE_MISSION);
    emit _vehicle->mavlinkMessageReceived(message);
}

/// All items of the second upload have gone, and MAV_MISSION_ACCEPTED of the first one comes only now. The vehicle does not
/// have the mission: it must not be reported as uploaded.
void VehicleAnswerTest::_oldAcceptedAfterTheLastItem()
{
    _connectAndUpload();
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy sent(manager, &MissionManager::sendComplete);
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailWriteFinalAckNoResponse, MAV_MISSION_ERROR);
    _whenAllHasArrived(2, [this]() {
        mockLink()->resetMissionItemHandler();
        _answer(MAV_MISSION_ACCEPTED);
    });
    manager->writeMissionItems(_threeItems());
    QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 20000);
    QCOMPARE(sent.first().at(0).toBool(), true);
    QCOMPARE(errors.count(), 1);
}

/// The same, but the last item was only lost: the vehicle asks for it again and must get it, although the app has begun to ask
/// what the vehicle has
void VehicleAnswerTest::_oldAcceptedAndTheLastItemIsWantedAgain()
{
    _connectAndUpload();
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy sent(manager, &MissionManager::sendComplete);
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailWriteFinalAckNoResponse, MAV_MISSION_ERROR);
    _whenAllHasArrived(2, [this]() {
        _answer(MAV_MISSION_ACCEPTED);
        _answer(MAV_MISSION_DENIED);    // ArduPilot, asked for the list while it waits for an item
        _request(1);
    });
    manager->writeMissionItems(_threeItems());
    QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 20000);
    QCOMPARE(errors.count(), 0);
    QCOMPARE(sent.first().at(0).toBool(), false);
    QTRY_COMPARE_WITH_TIMEOUT(mockLink()->receivedMavlinkMessageCount(MAVLINK_MSG_ID_MISSION_ITEM_INT), 3, 1000);
}

/// The same, but the vehicle does not take the last item. The user reads why
void VehicleAnswerTest::_oldAcceptedAndTheLastItemIsRefused()
{
    _connectAndUpload();
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy sent(manager, &MissionManager::sendComplete);
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailWriteFinalAckNoResponse, MAV_MISSION_ERROR);
    _whenAllHasArrived(2, [this]() {
        _answer(MAV_MISSION_ACCEPTED);
        _answer(MAV_MISSION_UNSUPPORTED);
    });
    manager->writeMissionItems(_threeItems());
    QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 20000);
    QCOMPARE(sent.first().at(0).toBool(), true);
    QCOMPARE(errors.count(), 1);
    QCOMPARE(errors.first().at(0).toInt(), static_cast<int>(PlanManager::VehicleAckError));
    const QString text = errors.first().at(1).toString();
    QVERIFY2(text.contains(QStringLiteral("not supported")) && text.contains(QStringLiteral("#2 ")), qPrintable(text));
}

/// What it costs when all is well: two short messages, and nothing for the first upload
void VehicleAnswerTest::_secondUploadAsksOnlyForTheNumber()
{
    _connectAndWait(MAV_AUTOPILOT_PX4);
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy sent(manager, &MissionManager::sendComplete);
    for (int upload = 0; upload < 2; ++upload) {
        mockLink()->clearReceivedMavlinkMessageCounts();
        sent.clear();
        manager->writeMissionItems(_threeItems());
        QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 20000);
        QCOMPARE(sent.first().at(0).toBool(), false);
        QCOMPARE(mockLink()->receivedMissionRequestListCount(MAV_MISSION_TYPE_MISSION), upload);
        QCOMPARE(mockLink()->receivedMavlinkMessageCount(MAVLINK_MSG_ID_MISSION_REQUEST_INT), 0);
        QCOMPARE(manager->missionItems().count(), 2);
    }
    QCOMPARE(errors.count(), 0);
}

/// What the user was told since LogManager had so many messages
QStringList VehicleAnswerTest::_saidSince(qsizetype before)
{
    QStringList said;
    const auto messages = LogManager::capturedMessages();
    for (qsizetype i = before; i < messages.size(); ++i) {
        if (messages[i].category == QStringLiteral("API.QGCApplication.AppMessage")) {
            said.append(messages[i].message);
        }
    }
    return said;
}

void VehicleAnswerTest::_answerAfterInProgressIsWaitedFor_data()
{
    QTest::addColumn<QList<int>>("inProgressMs");
    QTest::addColumn<int>("acceptedMs");
    QTest::newRow("later than a first answer may come") << QList<int>{0} << 1200;
    QTest::newRow("each one starts the wait again") << QList<int>{0, 1500} << 3000;
}

/// The vehicle says that it is working on the command. The app waited no longer for the result than for a first answer, and
/// said that the vehicle does not respond (#227). In the tests it now waits 2 s after each MAV_RESULT_IN_PROGRESS
void VehicleAnswerTest::_answerAfterInProgressIsWaitedFor()
{
    QFETCH(QList<int>, inProgressMs);
    QFETCH(int, acceptedMs);
    ignoreLogMessage("Vehicle.MavCommandQueue", QtWarningMsg, QRegularExpression("Giving up sending command"));
    _connectAndWait(MAV_AUTOPILOT_PX4);
    if (QTest::currentTestFailed()) {
        return;
    }
    // One that is sent again when there is no answer at all
    constexpr MAV_CMD command = MockLink::MAV_CMD_MOCKLINK_NO_RESPONSE;
    QSignalSpy results(_vehicle, &Vehicle::mavCommandResult);
    mockLink()->clearReceivedMavCommandCounts();
    const qsizetype before = LogManager::capturedMessages().size();
    _vehicle->sendMavCommand(MAV_COMP_ID_AUTOPILOT1, command, true /* showError */);
    for (const int ms : inProgressMs) {
        QTimer::singleShot(ms, Qt::PreciseTimer, mockLink(), [this]() {
            mockLink()->sendUnexpectedCommandAck(command, MAV_RESULT_IN_PROGRESS);
        });
    }
    QTimer::singleShot(acceptedMs, Qt::PreciseTimer, mockLink(), [this]() {
        mockLink()->sendUnexpectedCommandAck(command, MAV_RESULT_ACCEPTED);
    });

    QTRY_COMPARE_WITH_TIMEOUT(results.count(), 1, TestTimeout::mediumMs());
    QCOMPARE(results.first().at(2).toInt(), static_cast<int>(command));
    QCOMPARE(results.first().at(4).toInt(), static_cast<int>(MavCommandQueue::MavCmdResultCommandResultOnly));
    QCOMPARE(results.first().at(3).toInt(), static_cast<int>(MAV_RESULT_ACCEPTED));
    QCOMPARE(_saidSince(before), QStringList());
    QCOMPARE(mockLink()->receivedMavCommandCount(command), 1);
}

void VehicleAnswerTest::_silenceAfterInProgressIsSaidAsItIs_data()
{
    QTest::addColumn<bool>("inProgress");
    QTest::addColumn<QString>("text");
    QTest::newRow("no answer at all") << false << QStringLiteral("Vehicle did not respond to command: ");
    QTest::newRow("in progress, then silence") << true << QStringLiteral("The vehicle has received the command but has not reported the result: ");
}

/// The wait still ends. "Did not respond" is only true when there was no answer at all
void VehicleAnswerTest::_silenceAfterInProgressIsSaidAsItIs()
{
    QFETCH(bool, inProgress);
    QFETCH(QString, text);
    ignoreLogMessage("Vehicle.MavCommandQueue", QtWarningMsg, QRegularExpression("Giving up sending command"));
    _connectAndWait(MAV_AUTOPILOT_PX4);
    if (QTest::currentTestFailed()) {
        return;
    }
    constexpr MAV_CMD command = MockLink::MAV_CMD_MOCKLINK_NO_RESPONSE_NO_RETRY;
    QSignalSpy results(_vehicle, &Vehicle::mavCommandResult);
    const qsizetype before = LogManager::capturedMessages().size();
    QElapsedTimer clock;
    clock.start();
    _vehicle->sendMavCommand(MAV_COMP_ID_AUTOPILOT1, command, true /* showError */);
    if (inProgress) {
        mockLink()->sendUnexpectedCommandAck(command, MAV_RESULT_IN_PROGRESS);
    }

    QTRY_COMPARE_WITH_TIMEOUT(results.count(), 1, TestTimeout::mediumMs());
    const qint64 took = clock.elapsed();
    QCOMPARE(results.first().at(4).toInt(), static_cast<int>(MavCommandQueue::MavCmdResultFailureNoResponseToCommand));
    QVERIFY2((took >= 2000) == inProgress, qPrintable(QStringLiteral("%1 ms").arg(took)));
    const QStringList said = _saidSince(before);
    QCOMPARE(said.count(), 1);
    QVERIFY2(said.first().contains(text), qPrintable(said.first()));
}

void VehicleAnswerTest::_modeOfPx4ThatDoesNotChangeIsSaid_data()
{
    QTest::addColumn<bool>("land");
    QTest::addColumn<int>("lost");
    QTest::newRow("land, never arrives") << true << 3;
    QTest::newRow("land, the last try arrives") << true << 2;
    QTest::newRow("return, never arrives") << false << 3;
    QTest::newRow("return, the last try arrives") << false << 2;
}

/// The app sends SET_MODE three times, and nothing answers it. When the mode had not changed after that, the user was told
/// nothing and thought that the vehicle lands (#225)
void VehicleAnswerTest::_modeOfPx4ThatDoesNotChangeIsSaid()
{
    QFETCH(bool, land);
    QFETCH(int, lost);
    _connectAndWait(MAV_AUTOPILOT_PX4);
    if (QTest::currentTestFailed()) {
        return;
    }
    const QString mode = land ? _vehicle->firmwarePlugin()->landFlightMode() : _vehicle->firmwarePlugin()->rtlFlightMode();
    QVERIFY(!mode.isEmpty());
    QVERIFY(_vehicle->flightMode() != mode);

    // From here on this test stands between the app and the simulated vehicle
    int sent = 0;
    QVERIFY(QObject::disconnect(mockLink(), &MockLink::writeBytesQueuedSignal, nullptr, nullptr));
    (void) connect(mockLink(), &MockLink::writeBytesQueuedSignal, this, [this, &sent, lost](const QByteArray &bytes) {
        mavlink_message_t buffer{};
        mavlink_status_t parser{};
        for (const char byte : bytes) {
            mavlink_message_t message{};
            mavlink_status_t status{};
            if ((mavlink_frame_char_buffer(&buffer, &parser, static_cast<uint8_t>(byte), &message, &status) == MAVLINK_FRAMING_OK)
                && (message.msgid == MAVLINK_MSG_ID_SET_MODE) && (++sent <= lost)) {
                return;
            }
        }
        if (mockLink()) {
            (void) QMetaObject::invokeMethod(mockLink(), "_writeBytesQueued", Qt::DirectConnection, Q_ARG(QByteArray, bytes));
        }
    }, Qt::QueuedConnection);
    const auto stopListening = qScopeGuard([this]() {
        if (mockLink()) {
            (void) QObject::disconnect(mockLink(), &MockLink::writeBytesQueuedSignal, this, nullptr);
        }
    });

    const qsizetype before = LogManager::capturedMessages().size();
    if (land) {
        _vehicle->guidedModeLand();
    } else {
        _vehicle->guidedModeRTL(false);
    }

    const QStringList said = _saidSince(before);
    const bool arrives = lost < 3;
    QCOMPARE(sent, 3);
    QCOMPARE(_vehicle->flightMode() == mode, arrives);
    QVERIFY2(said.count() == (arrives ? 0 : 1), qPrintable(QStringLiteral("said to the user: \"%1\"").arg(said.join(QStringLiteral("; ")))));
    QVERIFY2(arrives || said.first().contains(mode), qPrintable(said.join(QStringLiteral("; "))));
}

UT_REGISTER_TEST(VehicleAnswerTest, TestLabel::Integration, TestLabel::Vehicle)
