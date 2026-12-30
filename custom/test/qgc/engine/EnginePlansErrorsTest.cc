#include "EnginePlansWorld.h"

#include "EnginePlansErrorsTest.h"

void EnginePlansErrorsTest::_everyReadingEnds_data()
{
    QTest::addColumn<QString>("what");
    for (const char *const what : {"no answer", "no answer to an item", "refused", "lost link", "engine failed", "engine stopped"}) {
        QTest::newRow(what) << QString::fromLatin1(what);
    }
}

/// With one error that says why, an empty list, and only once: whoever waits for the end would wait for ever
void EnginePlansErrorsTest::_everyReadingEnds()
{
    QFETCH(const QString, what);
    _startEngine();
    _connect(MAV_AUTOPILOT_PX4);
    put(_mockLink, MAV_MISSION_TYPE_MISSION, missionOf(MAV_AUTOPILOT_PX4));
    MissionManager *const manager = _vehicle->missionManager();
    QVERIFY(readWith(manager));
    QVERIFY(!manager->missionItems().isEmpty());

    using Handler = MockLinkMissionItemHandler;
    const Signals heard(manager);
    QString why;
    if (what == "no answer") {
        _mockLink->setMissionItemFailureMode(Handler::FailReadRequestListNoResponse, MAV_MISSION_ERROR);
        why = "does not answer";
    } else if (what == "refused") {
        _mockLink->setMissionItemFailureMode(Handler::FailReadRequest0ErrorAck, MAV_MISSION_DENIED);
        why = "broken off too often";           // it asks again: the error may have been for somebody else
    } else {
        _mockLink->setMissionItemFailureMode(Handler::FailReadRequest1NoResponse, MAV_MISSION_ERROR);
        why = "does not answer. Item 2";        // PX4 counts from 0, the user from 1
    }
    manager->loadFromVehicle();
    QVERIFY(manager->inProgress());
    QVERIFY(heard.errors.isEmpty());            // never before the call has returned
    if (what == "lost link") {
        QTest::qWait(300);
        _bridge->breaks(true);
        why = "is lost";
    } else if (what == "engine failed") {
        expectLogMessage("DroneHub.EngineHost", QtCriticalMsg, QRegularExpression(QStringLiteral("has failed and stays off: broken on purpose")));
        QTest::qWait(300);
        QVERIFY(_host->post([](EngineParts &) { throw std::runtime_error("broken on purpose"); }));
        why = "has failed: broken on purpose";
    } else if (what == "engine stopped") {
        QTest::qWait(300);
        _host->stop();
        why = "is not running";
    }
    QTRY_VERIFY_WITH_TIMEOUT(!manager->inProgress(), kWaitMsecs);
    QTest::qWait(300);
    QCOMPARE(heard.said, QStringList({"begins", "error", "ends", "items"}));
    QCOMPARE(heard.errors.count(), 1);
    QVERIFY2(heard.errors.first().contains(why), qPrintable(heard.errors.first()));
    QVERIFY(manager->missionItems().isEmpty());
    QVERIFY(!heard.back);
    QCOMPARE(_bridge->byApp(), 0);
    if (what == "engine failed") {
        verifyExpectedLogMessage();
    }
}

/// After the engine has failed nothing goes to the vehicle at all, whatever is asked for
void EnginePlansErrorsTest::_neverTheOldWay()
{
    expectLogMessage("DroneHub.EngineHost", QtCriticalMsg, QRegularExpression(QStringLiteral("has failed and stays off")));
    _startEngine();
    _connect(MAV_AUTOPILOT_ARDUPILOTMEGA);
    QVERIFY(_host->post([](EngineParts &) { throw std::runtime_error("broken on purpose"); }));
    QTRY_COMPARE_WITH_TIMEOUT(_host->state(), EngineHost::State::Failed, kWaitMsecs);
    verifyExpectedLogMessage();
    const int engine = _bridge->byEngine();
    for (const bool gone : {false, true}) {             // also when there is nobody any more who could do it
        if (gone) {
            _plans.reset();
        }
        for (const MAV_MISSION_TYPE part : kParts) {
            PlanManager *const manager = managerOf(_vehicle, part);
            const Signals heard(manager);
            QVERIFY(readWith(manager));
            manager->PlanManager::writeMissionItems({});
            QTRY_VERIFY_WITH_TIMEOUT(!manager->PlanManager::inProgress(), kWaitMsecs);
            manager->PlanManager::removeAll();
            QTRY_VERIFY_WITH_TIMEOUT(!manager->PlanManager::inProgress(), kWaitMsecs);
            QCOMPARE(heard.errors.count(), 3);
            QVERIFY(heard.said.contains("not sent"));
            QVERIFY(heard.said.contains("not erased"));
        }
    }
    QTest::qWait(2000);                                 // a timeout of the old way would send again
    QCOMPARE(_bridge->byApp(), 0);
    QCOMPARE(_bridge->byEngine(), engine);
}

void EnginePlansErrorsTest::_uploadAndEraseAreRefused()
{
    _startEngine();
    _connect(MAV_AUTOPILOT_PX4);
    put(_mockLink, MAV_MISSION_TYPE_MISSION, missionOf(MAV_AUTOPILOT_PX4));
    MissionManager *const manager = _vehicle->missionManager();
    QVERIFY(readWith(manager));
    const QStringList before = textOf(manager->missionItems());
    const int engine = _bridge->byEngine();
    {
        const Signals heard(manager);
        manager->writeMissionItems({new MissionItem(0, MAV_CMD_NAV_WAYPOINT, MAV_FRAME_GLOBAL, 0, 0, 0, 0, 1, 2, 3, true, false),
                                    new MissionItem(1, MAV_CMD_NAV_LAND, MAV_FRAME_GLOBAL, 0, 0, 0, 0, 1, 2, 3, true, false)});
        QVERIFY(manager->inProgress());
        QTRY_VERIFY_WITH_TIMEOUT(!manager->inProgress(), kWaitMsecs);
        QCOMPARE(heard.said, QStringList({"begins", "error", "ends", "not sent"}));
        QVERIFY2(heard.errors.first().contains("Nothing was sent"), qPrintable(heard.errors.first()));
        QCOMPARE(textOf(manager->missionItems()), before);
    }
    {
        const Signals heard(manager);
        manager->removeAll();
        QTRY_VERIFY_WITH_TIMEOUT(!manager->inProgress(), kWaitMsecs);
        QCOMPARE(heard.said, QStringList({"begins", "error", "ends", "not erased"}));
    }
    QCOMPARE(_bridge->byApp(), 0);
    QCOMPARE(_bridge->byEngine(), engine);
    QVERIFY(readWith(manager));                         // the vehicle still has it
    QCOMPARE(textOf(manager->missionItems()), before);
}

/// The answer finds nobody, and touches nothing that is gone (ASan)
void EnginePlansErrorsTest::_vehicleGoesInTheMiddle()
{
    _startEngine();
    _connect(MAV_AUTOPILOT_PX4);
    put(_mockLink, MAV_MISSION_TYPE_MISSION, missionOf(MAV_AUTOPILOT_PX4));
    _mockLink->setMissionItemFailureMode(MockLinkMissionItemHandler::FailReadRequest1NoResponse, MAV_MISSION_ERROR);
    _vehicle->missionManager()->loadFromVehicle();
    QTest::qWait(300);
    QVERIFY(_vehicle->missionManager()->inProgress());
    _bridge->detach();
    _disconnectMockLink();
    QVERIFY(!_vehicle);
    // The engine still tries, and gives up when it has lost the vehicle
    const auto loading = std::make_shared<std::atomic<bool>>(true);
    const auto ended = [this, loading]() {
        (void) _host->post([loading](EngineParts &parts) {
            bool any = false;
            for (const auto &vehicle : parts.engine.vehicles()) {
                any = any || parts.missions.status(vehicle.systemId, dh::MissionPart::Mission).state == dh::Missions::State::Loading;
            }
            *loading = any;
        });
        QTest::qWait(100);
        return !*loading;
    };
    QVERIFY(QTest::qWaitFor(ended, kWaitMsecs));
    QTest::qWait(300);
}

void EnginePlansErrorsTest::_connectsAlthoughNothingCanBeRead()
{
    _startEngine();
    _bridge->breaks(true);                              // the app hears the vehicle, and the engine does not
    _connect(MAV_AUTOPILOT_PX4);
    QVERIFY(_vehicle && _vehicle->initialPlanRequestComplete());
    QVERIFY(_vehicle->missionManager()->missionItems().isEmpty());
    QCOMPARE(_bridge->byApp(), 0);
}

UT_REGISTER_TEST(EnginePlansErrorsTest, TestLabel::Integration, TestLabel::Vehicle)
