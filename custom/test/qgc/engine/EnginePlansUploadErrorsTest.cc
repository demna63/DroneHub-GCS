#include "EnginePlansSending.h"

#include "EnginePlansUploadErrorsTest.h"

void EnginePlansUploadErrorsTest::_armedIsRefused()
{
    _startEngine();
    _connect(MAV_AUTOPILOT_PX4);
    MissionManager *const manager = _vehicle->missionManager();
    _mockLink->setArmed(true);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->armed(), kWaitMsecs);
    QTest::qWait(1500);                                 // the engine hears the same heartbeats
    const int sent = _bridge->byEngine();
    const Signals heard(manager);
    manager->writeMissionItems(planned());
    QTRY_VERIFY_WITH_TIMEOUT(!manager->inProgress(), kWaitMsecs);
    QCOMPARE(heard.said, QStringList({"begins", "error", "ends", "not sent"}));
    QVERIFY2(heard.errors.first().contains("armed") && heard.errors.first().contains("Nothing was sent"), qPrintable(heard.errors.first()));
    QCOMPARE(_bridge->byEngine(), sent);
    QCOMPARE(_bridge->byApp(), 0);
}

void EnginePlansUploadErrorsTest::_refusedItemIsNamed()
{
    _startEngine();
    _connect(MAV_AUTOPILOT_PX4);
    MissionManager *const manager = _vehicle->missionManager();
    _mockLink->setMissionItemFailureMode(MockLinkMissionItemHandler::FailWriteRequest1ErrorAck, MAV_MISSION_UNSUPPORTED);
    const Signals heard(manager);
    manager->writeMissionItems(planned());
    QTRY_VERIFY_WITH_TIMEOUT(!manager->inProgress(), kWaitMsecs);
    // After it the app gets what the vehicle has now
    QCOMPARE(heard.said, QStringList({"begins", "error", "ends", "not sent", "items"}));
    const QStringList shown = textOf(manager->missionItems());
    _mockLink->setMissionItemFailureMode(MockLinkMissionItemHandler::FailNone, MAV_MISSION_ERROR);
    QVERIFY(readWith(manager));
    QCOMPARE(shown, textOf(manager->missionItems()));
    QVERIFY2(heard.errors.first().contains("does not support this command"), qPrintable(heard.errors.first()));
    QVERIFY2(heard.errors.first().contains(MissionCommandTree::instance()->friendlyName(MAV_CMD_NAV_TAKEOFF)), qPrintable(heard.errors.first()));
    QCOMPARE(_bridge->byApp(), 0);
}

/// The toolbar and the confirmation of Arm show planWarning
void EnginePlansUploadErrorsTest::_brokenOffIsSaidUntilTheNextUpload()
{
    _startEngine();
    _connect(MAV_AUTOPILOT_PX4);
    MissionManager *const manager = _vehicle->missionManager();
    _mockLink->setMissionItemFailureMode(MockLinkMissionItemHandler::FailWriteRequest1NoResponse, MAV_MISSION_ERROR);
    const Signals heard(manager);
    manager->writeMissionItems(planned());
    QTRY_VERIFY_WITH_TIMEOUT(!manager->inProgress(), 2 * kWaitMsecs);
    QCOMPARE(heard.said.mid(0, 4), QStringList({"begins", "error", "ends", "not sent"}));
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->planWarning().contains("broken off"), kWaitMsecs);
    QVERIFY2(_vehicle->planWarning().contains("mission"), qPrintable(_vehicle->planWarning()));

    _mockLink->setMissionItemFailureMode(MockLinkMissionItemHandler::FailNone, MAV_MISSION_ERROR);
    QCOMPARE(saidBy(manager, [manager]() { manager->writeMissionItems(planned()); }), QStringList({"sent"}));
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->planWarning().isEmpty(), kWaitMsecs);
    QCOMPARE(_bridge->byApp(), 0);
}

/// An empty list in the app only says that nothing could be read
void EnginePlansUploadErrorsTest::_unreadIsNotErased()
{
    _startEngine();
    _connect(MAV_AUTOPILOT_PX4);
    put(_mockLink, MAV_MISSION_TYPE_FENCE, fenceOf());
    GeoFenceManager *const manager = _vehicle->geoFenceManager();
    _mockLink->setMissionItemFailureMode(MockLinkMissionItemHandler::FailReadRequest0ErrorAck, MAV_MISSION_DENIED);
    QVERIFY(readWith(manager));
    QVERIFY(manager->PlanManager::missionItems().isEmpty());
    _mockLink->setMissionItemFailureMode(MockLinkMissionItemHandler::FailNone, MAV_MISSION_ERROR);
    const int sent = _bridge->byEngine();
    const QStringList written = saidBy(manager, [manager]() {
        QmlObjectListModel polygons, circles;
        manager->sendToVehicle(QGeoCoordinate(), polygons, circles);
    });
    QVERIFY2(written.first().contains("could not be read") && written.contains("not sent"), qPrintable(written.join(' ')));
    const QStringList erased = saidBy(manager, [manager]() { manager->removeAll(); });
    QVERIFY2(erased.first().contains("could not be read") && erased.contains("not erased"), qPrintable(erased.join(' ')));
    QCOMPARE(_bridge->byEngine(), sent);

    QVERIFY(readWith(manager));                         // it is all still there, and now the user has seen it
    QCOMPARE(manager->PlanManager::missionItems().count(), fenceOf().count());
    QVERIFY(saidBy(manager, [manager]() { manager->removeAll(); }).contains("erased"));
    QVERIFY(readWith(manager));
    QVERIFY(manager->PlanManager::missionItems().isEmpty());

    // One of their own may always go there
    put(_mockLink, MAV_MISSION_TYPE_FENCE, fenceOf());
    _mockLink->setMissionItemFailureMode(MockLinkMissionItemHandler::FailReadRequest0ErrorAck, MAV_MISSION_DENIED);
    QVERIFY(readWith(manager));
    _mockLink->setMissionItemFailureMode(MockLinkMissionItemHandler::FailNone, MAV_MISSION_ERROR);
    QVERIFY(saidBy(manager, [manager]() { sendFence(manager, 20); }).contains("sent"));
    QCOMPARE(_bridge->byApp(), 0);
}

/// The engine tries for some 35 s. The pilot reads after 10 that it is not the app that hangs
void EnginePlansUploadErrorsTest::_silentVehicleIsSaid()
{
    _startEngine();
    _connect(MAV_AUTOPILOT_PX4);
    MissionManager *const manager = _vehicle->missionManager();
    QVERIFY(_vehicle->planWarning().isEmpty());
    _mockLink->setMissionItemFailureMode(MockLinkMissionItemHandler::FailReadRequestListNoResponse, MAV_MISSION_ERROR);
    QElapsedTimer timer;
    timer.start();
    manager->loadFromVehicle();
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->planWarning().contains("keeps trying"), kWaitMsecs);
    QVERIFY(manager->inProgress());
    QVERIFY2(timer.elapsed() >= 9500 && timer.elapsed() < 15000, qPrintable(QString::number(timer.elapsed())));
    QTRY_VERIFY_WITH_TIMEOUT(!manager->inProgress(), kWaitMsecs);
    QVERIFY(_vehicle->planWarning().isEmpty());
}

UT_REGISTER_TEST(EnginePlansUploadErrorsTest, TestLabel::Integration, TestLabel::Vehicle)
