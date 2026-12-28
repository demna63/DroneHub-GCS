#include "VehicleAnswerTest.h"

#include "Fact.h"
#include "FactMetaData.h"
#include "MAVLinkProtocol.h"
#include "MissionItem.h"
#include "MissionManager.h"
#include "MockLink.h"
#include "ParameterManager.h"
#include "Vehicle.h"

#include <QtCore/QScopeGuard>
#include <QtTest/QSignalSpy>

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

QList<MissionItem*> VehicleAnswerTest::_threeItems()
{
    QList<MissionItem*> items;
    for (int i = 0; i < 3; ++i) {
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

/// The same, but the error comes before MISSION_COUNT. Then PX4 has ended the transfer and answers no request of an item
void VehicleAnswerTest::_breakOffOvertakesTheCount()
{
    _connectAndWait(MAV_AUTOPILOT_PX4);
    MissionManager *const manager = _vehicle->missionManager();
    QSignalSpy sent(manager, &MissionManager::sendComplete);
    manager->writeMissionItems(_threeItems());
    QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 20000);

    QSignalSpy errors(manager, &MissionManager::error);
    QSignalSpy loaded(manager, &MissionManager::newMissionItemsAvailable);
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailReadRequest1NoResponse, MAV_MISSION_ERROR);
    manager->loadFromVehicle();
    int firstItems = 0;
    // Item 0 comes a second time only when the app has asked for the list again: now the vehicle answers
    (void) connect(manager, &MissionManager::progressPctChanged, this, [this, &firstItems](double progress) {
        if (progress == 0 && ++firstItems == 2) {
            mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailNone, MAV_MISSION_ERROR);
        }
    });
    _answer(MAV_MISSION_ERROR);
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 20000);
    QCOMPARE(errors.count(), 0);
    QVERIFY(firstItems >= 2);
    QCOMPARE(manager->missionItems().count(), 2); // PX4 does not get the home position
}

UT_REGISTER_TEST(VehicleAnswerTest, TestLabel::Integration, TestLabel::Vehicle)
