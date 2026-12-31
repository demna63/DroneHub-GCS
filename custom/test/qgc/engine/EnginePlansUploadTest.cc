#include "EnginePlansSending.h"

#include "EnginePlansUploadTest.h"

namespace {

const QList<QGeoCoordinate> kRally = {{42.66000212, 44.64000232, 40.5}, {-42.66000252, -44.64000272, 41}};

}  // namespace

void EnginePlansUploadTest::_uploadsTheSameAsTheOldWay_data()
{
    QTest::addColumn<int>("autopilot");
    QTest::newRow("PX4") << int(MAV_AUTOPILOT_PX4);
    QTest::newRow("ArduPilot") << int(MAV_AUTOPILOT_ARDUPILOTMEGA);
}

/// What the vehicle has afterwards, to the last digit, and what the managers say
void EnginePlansUploadTest::_uploadsTheSameAsTheOldWay()
{
    QFETCH(const int, autopilot);
    const auto sendAll = [this, autopilot]() {
        QStringList all;
        _connect(MAV_AUTOPILOT(autopilot));
        if (QTest::currentTestFailed()) {
            return all;
        }
        MissionManager *const mission = _vehicle->missionManager();
        GeoFenceManager *const fence = _vehicle->geoFenceManager();
        RallyPointManager *const rally = _vehicle->rallyPointManager();
        all << "mission:" << saidBy(mission, [mission]() { mission->writeMissionItems(planned()); });
        all << "fence:" << saidBy(fence, [fence]() { sendFence(fence, 12.5); }) << QString::number(fence->polygons().count()) << QString::number(fence->circles().count());
        all << "rally:" << saidBy(rally, [rally]() { rally->sendToVehicle(kRally); }) << QString::number(rally->points().count());
        for (const MAV_MISSION_TYPE part : kParts) {            // as it is in the vehicle
            (void) readWith(managerOf(_vehicle, part));
            all << textOf(managerOf(_vehicle, part)->missionItems());
        }
        all << "smaller:" << saidBy(mission, [mission]() { mission->writeMissionItems(planned(1)); });
        (void) readWith(mission);
        all << textOf(mission->missionItems());
        all << "erased:" << saidBy(mission, [mission]() { mission->removeAll(); }) << saidBy(fence, [fence]() { fence->removeAll(); })
            << saidBy(rally, [rally]() { rally->removeAll(); });
        for (const MAV_MISSION_TYPE part : {MAV_MISSION_TYPE_FENCE, MAV_MISSION_TYPE_RALLY}) {
            (void) readWith(managerOf(_vehicle, part));
            all << textOf(managerOf(_vehicle, part)->missionItems());
        }
        return all;
    };
    const QStringList old = sendAll();
    QVERIFY(!QTest::currentTestFailed());
    QVERIFY(old.contains("sent") && old.contains("erased") && !old.join(' ').contains("error"));
    _bridge->detach();
    _disconnectMockLink();
    _bridge.reset();

    _startEngine();
    const QStringList now = sendAll();
    QVERIFY(!QTest::currentTestFailed());
    QCOMPARE(now, old);
    QCOMPARE(_bridge->byApp(), 0);
    QVERIFY(_vehicle->planWarning().isEmpty());
}

/// Two things that PlanManager does not do itself. It keeps the target of DO_JUMP as PX4 counts, until the mission is read again, and it cuts
/// a position off where it should round it: 42.66 becomes 42.65999992
void EnginePlansUploadTest::_showsWhatTheVehicleHas_data()
{
    _uploadsTheSameAsTheOldWay_data();
}

void EnginePlansUploadTest::_showsWhatTheVehicleHas()
{
    QFETCH(const int, autopilot);
    _startEngine();
    _connect(MAV_AUTOPILOT(autopilot));
    MissionManager *const manager = _vehicle->missionManager();
    const bool home = autopilot == MAV_AUTOPILOT_ARDUPILOTMEGA;
    QCOMPARE(saidBy(manager, [manager]() { manager->writeMissionItems(planned(3, {42.66, 44.64, 1750.25})); }), QStringList({"sent"}));
    const QStringList shown = textOf(manager->missionItems());
    QCOMPARE(manager->missionItems().count(), 6 + int(home));
    QCOMPARE(manager->missionItems()[4 + int(home)]->param1(), 2.0);
    if (home) {
        QCOMPARE(std::llround(manager->missionItems()[0]->param5() * 1e7), 426600000LL);
    }
    QVERIFY(readWith(manager));
    QCOMPARE(textOf(manager->missionItems()), shown);
}

/// As a mission that is resumed: it is uploaded alone, and the geofence is still there
void EnginePlansUploadTest::_theOtherPartsStay()
{
    _startEngine();
    _connect(MAV_AUTOPILOT_ARDUPILOTMEGA);
    put(_mockLink, MAV_MISSION_TYPE_MISSION, missionOf(MAV_AUTOPILOT_ARDUPILOTMEGA).mid(0, 5));      // without DO_JUMP
    put(_mockLink, MAV_MISSION_TYPE_FENCE, fenceOf());
    put(_mockLink, MAV_MISSION_TYPE_RALLY, rallyOf());
    MissionManager *const manager = _vehicle->missionManager();
    QVERIFY(readWith(manager));
    QSignalSpy ready(manager, &MissionManager::resumeMissionReady);
    const int before = int(manager->missionItems().count());
    manager->generateResumeMission(3);
    QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 1, kWaitMsecs);
    QVERIFY(manager->missionItems().count() < before);
    QVERIFY(readWith(_vehicle->geoFenceManager()));
    QCOMPARE(static_cast<PlanManager *>(_vehicle->geoFenceManager())->missionItems().count(), fenceOf().count());
    QVERIFY(readWith(_vehicle->rallyPointManager()));
    QCOMPARE(static_cast<PlanManager *>(_vehicle->rallyPointManager())->missionItems().count(), rallyOf().count());
    QCOMPARE(_bridge->byApp(), 0);
}

/// "Remove all" of the geofence erases the geofence, and neither the mission nor the rally points: each part is erased for itself
void EnginePlansUploadTest::_erasingOnePartLeavesTheOthers()
{
    _startEngine();
    _connect(MAV_AUTOPILOT_ARDUPILOTMEGA);
    put(_mockLink, MAV_MISSION_TYPE_MISSION, missionOf(MAV_AUTOPILOT_ARDUPILOTMEGA).mid(0, 5));
    put(_mockLink, MAV_MISSION_TYPE_FENCE, fenceOf());
    put(_mockLink, MAV_MISSION_TYPE_RALLY, rallyOf());
    QList<QStringList> before;
    for (const MAV_MISSION_TYPE part : {MAV_MISSION_TYPE_MISSION, MAV_MISSION_TYPE_FENCE, MAV_MISSION_TYPE_RALLY}) {
        QVERIFY(readWith(managerOf(_vehicle, part)));
        before << textOf(managerOf(_vehicle, part)->missionItems());
    }
    QVERIFY(!before[0].isEmpty() && !before[1].isEmpty() && !before[2].isEmpty());

    GeoFenceManager *const fence = _vehicle->geoFenceManager();
    const QStringList said = saidBy(fence, [fence]() { fence->removeAll(); });
    QVERIFY2(said.contains("erased"), qPrintable(said.join(' ')));

    QList<QStringList> after;       // read again from the vehicle: what the app remembers proves nothing
    for (const MAV_MISSION_TYPE part : {MAV_MISSION_TYPE_MISSION, MAV_MISSION_TYPE_FENCE, MAV_MISSION_TYPE_RALLY}) {
        QVERIFY(readWith(managerOf(_vehicle, part)));
        after << textOf(managerOf(_vehicle, part)->missionItems());
    }
    QCOMPARE(after[0], before[0]);
    QVERIFY2(after[1].isEmpty(), qPrintable(after[1].join(' ')));
    QCOMPARE(after[2], before[2]);
    QCOMPARE(_bridge->byApp(), 0);
}

/// The engine reads every upload back itself. The check of GeoFenceManager does not do it a second time on the same slow link
void EnginePlansUploadTest::_fenceIsReadBackOnce()
{
    _startEngine();
    _connect(MAV_AUTOPILOT_ARDUPILOTMEGA);
    GeoFenceManager *const manager = _vehicle->geoFenceManager();
    QTest::qWait(300);
    const int before = _bridge->byEngine();
    const QStringList said = saidBy(manager, [manager]() { sendFence(manager, 20); });
    QVERIFY2(said.contains("sent"), qPrintable(said.join(' ')));
    constexpr int kItems = 4;                           // three corners and a circle
    constexpr int kUpload = 1 + kItems;                 // the count, the items
    constexpr int kReading = 1 + kItems + 1;            // the request, those of the items, the answer
    const int sent = _bridge->byEngine() - before;
    QVERIFY2(sent >= kUpload + kReading && sent < kUpload + 2 * kReading, qPrintable(QString::number(sent)));
    QCOMPARE(_bridge->byApp(), 0);
}

UT_REGISTER_TEST(EnginePlansUploadTest, TestLabel::Integration, TestLabel::Vehicle)
