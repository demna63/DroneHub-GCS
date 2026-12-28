#include "PlanUploadTest.h"

#include "GeoFenceController.h"
#include "GeoFenceManager.h"
#include "MissionCommandTree.h"
#include "MissionController.h"
#include "MissionManager.h"
#include "MockLink.h"
#include "PlanMasterController.h"
#include "QmlObjectListModel.h"
#include "RallyPointController.h"
#include "RallyPointManager.h"
#include "Vehicle.h"

#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTemporaryDir>
#include <QtTest/QSignalSpy>

namespace {
const QGeoCoordinate kPlace(42.66, 44.64);

// The simulated vehicle always has a geofence and rally points, and Vehicle::_setCapabilities is private. An explicit
// instantiation may name it
template <auto method>
struct Capabilities
{
    friend void setCapabilities(Vehicle *vehicle, uint64_t bits) { (vehicle->*method)(bits); }
};
template struct Capabilities<&Vehicle::_setCapabilities>;
void setCapabilities(Vehicle *vehicle, uint64_t bits);
}

void PlanUploadTest::init()
{
    VehicleTestManualConnect::init();
    // Said by the simulated vehicle, not by what is tested here
    ignoreLogMessage("ComponentInformation.CompInfoGeneral", QtWarningMsg, QRegularExpression("schema validation"));
    ignoreLogMessage("default", QtInfoMsg, QRegularExpression("."));
}

std::unique_ptr<PlanMasterController> PlanUploadTest::_connectAndPlan()
{
    auto plan = std::make_unique<PlanMasterController>();
    plan->setFlyView(false);
    plan->start();
    _connectMockLink(MAV_AUTOPILOT_PX4);
    if (!_vehicle || !QTest::qWaitFor([this]() { return _vehicle->initialPlanRequestComplete(); }, 20000)
            || !QTest::qWaitFor([&plan]() { return !plan->syncInProgress(); }, 10000)) {
        return nullptr;
    }
    MissionController *const mission = plan->missionController();
    (void) mission->insertTakeoffItem(kPlace, 1);
    (void) mission->insertSimpleMissionItem(kPlace.atDistanceAndAzimuth(100, 0), 2);
    plan->geoFenceController()->addInclusionCircle(kPlace.atDistanceAndAzimuth(300, 315), kPlace.atDistanceAndAzimuth(300, 135));
    plan->rallyPointController()->addPoint(kPlace);
    return plan;
}

void PlanUploadTest::_uploadRefusing(PlanMasterController &plan, const QStringList &parts)
{
    const auto refuse = [this, parts](const QString &part) {
        mockLink()->setMissionItemFailureMode(parts.contains(part) ? MockLinkMissionItemHandler::FailWriteRequest0ErrorAck
                                                                   : MockLinkMissionItemHandler::FailNone, MAV_MISSION_NO_SPACE);
    };
    // PlanMasterController begins with the next part in the slot of sendComplete: the vehicle has to know before that
    QObject context;
    const auto next = [&context, refuse](auto *manager, const QString &part) {
        using Manager = std::remove_pointer_t<decltype(manager)>;
        (void) connect(manager, &Manager::inProgressChanged, &context, [refuse, part](bool inProgress) {
            if (!inProgress) {
                refuse(part);
            }
        });
    };
    next(_vehicle->missionManager(), QStringLiteral("fence"));
    next(_vehicle->geoFenceManager(), QStringLiteral("rally"));
    refuse(QStringLiteral("mission"));
    QSignalSpy finished(&plan, &PlanMasterController::uploadFinished);
    plan.sendToVehicle();
    QVERIFY(plan.uploading());
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 30000);
    QCOMPARE(finished.first().first().toBool(), parts.isEmpty());
    QCOMPARE(plan.dirtyForUpload(), !parts.isEmpty());
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailNone, MAV_MISSION_ACCEPTED);
}

void PlanUploadTest::_onePartFails_data()
{
    QTest::addColumn<QString>("part");
    QTest::addColumn<QString>("name");
    QTest::newRow("mission") << QStringLiteral("mission") << QStringLiteral("mission");
    QTest::newRow("geofence") << QStringLiteral("fence") << QStringLiteral("geofence");
    QTest::newRow("rally points") << QStringLiteral("rally") << QStringLiteral("rally points");
}

void PlanUploadTest::_onePartFails()
{
    QFETCH(QString, part);
    QFETCH(QString, name);
    const auto plan = _connectAndPlan();
    QVERIFY(plan);
    QSignalSpy missionSent(_vehicle->missionManager(), &MissionManager::sendComplete);
    QSignalSpy fenceSent(_vehicle->geoFenceManager(), &GeoFenceManager::sendComplete);
    QSignalSpy rallySent(_vehicle->rallyPointManager(), &RallyPointManager::sendComplete);

    // One message about the whole plan, and none more about the part
    expectAppMessage(QRegularExpression(QStringLiteral("incomplete\\. Not uploaded: %1\\. (.|\\n)*%1: ").arg(name)));
    _uploadRefusing(*plan, {part});
    if (QTest::currentTestFailed()) {
        return;
    }
    verifyExpectedLogMessage();
    QCOMPARE(missionSent.count(), 1);
    QCOMPARE(fenceSent.count(), 1);
    QCOMPARE(rallySent.count(), 1);
    QCOMPARE(missionSent.first().first().toBool(), part == QStringLiteral("mission"));
    QCOMPARE(fenceSent.first().first().toBool(), part == QStringLiteral("fence"));
    QCOMPARE(rallySent.first().first().toBool(), part == QStringLiteral("rally"));
    QCOMPARE(_vehicle->missingPlanParts(), QStringList(name));
    QVERIFY(_vehicle->planWarning().contains(QStringLiteral("incomplete")));

    // It goes only when all is in the vehicle
    _uploadRefusing(*plan, {});
    QVERIFY2(_vehicle->planWarning().isEmpty(), qPrintable(_vehicle->planWarning()));
}

void PlanUploadTest::_allPartsFail()
{
    const auto plan = _connectAndPlan();
    QVERIFY(plan);
    expectAppMessage(QRegularExpression(QStringLiteral("Not uploaded: mission, geofence, rally points\\. (.|\\n)*mission: (.|\\n)*geofence: (.|\\n)*rally points: ")));
    _uploadRefusing(*plan, {QStringLiteral("mission"), QStringLiteral("fence"), QStringLiteral("rally")});
    verifyExpectedLogMessage();
    QCOMPARE(_vehicle->missingPlanParts().count(), 3);
}

/// Who clears the plan in the vehicle has no incomplete one there
void PlanUploadTest::_clearedPlanIsNotIncomplete()
{
    const auto plan = _connectAndPlan();
    QVERIFY(plan);
    expectAppMessage(QRegularExpression(QStringLiteral("Not uploaded: geofence")));
    _uploadRefusing(*plan, {QStringLiteral("fence")});
    verifyExpectedLogMessage();
    QVERIFY(!_vehicle->planWarning().isEmpty());
    plan->removeAllFromVehicle();
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->planWarning().isEmpty(), 10000);
}

/// Such a part cannot be sent. It must not disappear without a word when the plan has one
void PlanUploadTest::_partThatTheVehicleDoesNotSupport()
{
    const auto plan = _connectAndPlan();
    QVERIFY(plan);
    setCapabilities(_vehicle, MAV_PROTOCOL_CAPABILITY_MAVLINK2 | MAV_PROTOCOL_CAPABILITY_MISSION_INT);
    QVERIFY(!plan->geoFenceController()->supported());
    QVERIFY(!plan->rallyPointController()->supported());

    QSignalSpy finished(plan.get(), &PlanMasterController::uploadFinished);
    expectAppMessage(QRegularExpression(QStringLiteral("Not uploaded: geofence, rally points\\.")));
    plan->sendToVehicle();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 30000);
    verifyExpectedLogMessage();
    QCOMPARE(finished.first().first().toBool(), false);
    QVERIFY(plan->dirtyForUpload());

    // Without these parts there is nothing to miss
    plan->geoFenceController()->removeAll();
    plan->rallyPointController()->removeAll();
    finished.clear();
    plan->sendToVehicle();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 30000);
    QCOMPARE(finished.first().first().toBool(), true);
    QVERIFY(_vehicle->planWarning().isEmpty());
}

void PlanUploadTest::_openedPlanHasCommandsThatPX4Refuses_data()
{
    QTest::addColumn<int>("autopilot");
    QTest::addColumn<bool>("saved");        // with the commands, or without them
    QTest::addColumn<bool>("warned");
    QTest::newRow("PX4") << static_cast<int>(MAV_AUTOPILOT_PX4) << true << true;
    QTest::newRow("PX4, other commands") << static_cast<int>(MAV_AUTOPILOT_PX4) << false << false;
    QTest::newRow("ArduPilot") << static_cast<int>(MAV_AUTOPILOT_ARDUPILOTMEGA) << true << false;
}

/// The Plan view does not offer the two commands any more, but a saved plan can have them. The user hears it when the plan
/// is opened, not after the upload (#138). The plan is opened as it is
void PlanUploadTest::_openedPlanHasCommandsThatPX4Refuses()
{
    QFETCH(int, autopilot);
    QFETCH(bool, saved);
    QFETCH(bool, warned);
    PlanMasterController plan;
    plan.setFlyView(false);
    plan.start();
    _connectMockLink(static_cast<MAV_AUTOPILOT>(autopilot));
    QVERIFY(_vehicle);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->initialPlanRequestComplete(), 20000);
    QTRY_VERIFY_WITH_TIMEOUT(!plan.syncInProgress(), 10000);

    QJsonArray items;
    const QList<int> commands = saved ? QList<int>{MAV_CMD_NAV_WAYPOINT, MAV_CMD_DO_SET_SERVO, MAV_CMD_CONDITION_YAW}
                                      : QList<int>{MAV_CMD_NAV_WAYPOINT, MAV_CMD_DO_SET_ACTUATOR, MAV_CMD_DO_CHANGE_SPEED};
    for (const int command : commands) {
        const bool place = command == MAV_CMD_NAV_WAYPOINT;
        items.append(QJsonObject{{"type", "SimpleItem"}, {"command", command}, {"autoContinue", true}, {"doJumpId", items.count() + 1},
                                 {"frame", place ? MAV_FRAME_GLOBAL_RELATIVE_ALT : MAV_FRAME_MISSION},
                                 {"params", place ? QJsonArray{0, 0, 0, 0, kPlace.latitude(), kPlace.longitude(), 30} : QJsonArray{1, 1, 0, 0, 0, 0, 0}}});
    }
    const QJsonObject json{{"fileType", "Plan"}, {"groundStation", "test"}, {"version", 1},
                           {"mission", QJsonObject{{"version", 2}, {"firmwareType", autopilot}, {"vehicleType", MAV_TYPE_QUADROTOR},
                                                   {"plannedHomePosition", QJsonArray{kPlace.latitude(), kPlace.longitude(), 1750}}, {"items", items}}},
                           {"geoFence", QJsonObject{{"version", 2}, {"polygons", QJsonArray()}, {"circles", QJsonArray()}}},
                           {"rallyPoints", QJsonObject{{"version", 2}, {"points", QJsonArray()}}}};
    QTemporaryDir folder;
    QFile file(folder.filePath(QStringLiteral("saved.plan")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    (void) file.write(QJsonDocument(json).toJson());
    file.close();

    if (warned) {   // any other message is an error of the test
        MissionCommandTree *const tree = MissionCommandTree::instance();
        expectAppMessage(QRegularExpression(QStringLiteral("PX4.*#2 %1, #3 %2").arg(QRegularExpression::escape(tree->friendlyName(MAV_CMD_DO_SET_SERVO)),
                                                                                  QRegularExpression::escape(tree->friendlyName(MAV_CMD_CONDITION_YAW)))));
    }
    plan.loadFromFile(file.fileName());
    if (warned) {
        verifyExpectedLogMessage();
    }
    QVERIFY(!plan.currentPlanFile().isEmpty());
    QCOMPARE(plan.missionController()->visualItems()->count(), 1 + commands.count());
}

UT_REGISTER_TEST(PlanUploadTest, TestLabel::Integration, TestLabel::Vehicle)
