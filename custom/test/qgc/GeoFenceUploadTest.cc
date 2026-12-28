#include "GeoFenceUploadTest.h"

#include "GeoFenceManager.h"
#include "MockLink.h"
#include "QmlObjectListModel.h"
#include "Vehicle.h"

#include <QtTest/QSignalSpy>

namespace {

void addTriangle(QmlObjectListModel &polygons)
{
    auto *const polygon = new QGCFencePolygon(true /* inclusion */, &polygons);
    polygon->appendVertex(QGeoCoordinate(42.660, 44.640));
    polygon->appendVertex(QGeoCoordinate(42.664, 44.640));
    polygon->appendVertex(QGeoCoordinate(42.664, 44.646));
    polygons.append(polygon);
}

} // namespace

void GeoFenceUploadTest::init()
{
    VehicleTestManualConnect::init();
    // Said by the simulated vehicle, not by what is tested here
    ignoreLogMessage("ComponentInformation.CompInfoGeneral", QtWarningMsg, QRegularExpression("schema validation"));
    ignoreLogMessage("API.QGCApplication.AppMessage", QtDebugMsg, QRegularExpression("showAppMessage"));
    ignoreLogMessage("default", QtInfoMsg, QRegularExpression("."));
}

void GeoFenceUploadTest::_connect()
{
    _connectMockLink(MAV_AUTOPILOT_PX4);
    QVERIFY(_vehicle);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->initialPlanRequestComplete(), 20000);
    QTRY_VERIFY_WITH_TIMEOUT(!_vehicle->geoFenceManager()->inProgress(), 10000);
}

void GeoFenceUploadTest::_sentStaysWhenNotReadBack()
{
    _connect();
    if (QTest::currentTestFailed()) {
        return;
    }
    GeoFenceManager *const manager = _vehicle->geoFenceManager();
    QSignalSpy sent(manager, &GeoFenceManager::sendComplete);
    QSignalSpy errors(manager, &GeoFenceManager::error);
    QSignalSpy checked(manager, &GeoFenceManager::vehicleChecked);
    QmlObjectListModel polygons;
    QmlObjectListModel circles;
    addTriangle(polygons);

    // Only reads fail: the vehicle accepts the geofence
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailReadRequestListNoResponse, MAV_MISSION_ACCEPTED);
    manager->sendToVehicle(QGeoCoordinate(), polygons, circles);
    QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 30000);

    QCOMPARE(sent.first().first().toBool(), true);      // Not known to be there: not "uploaded"
    QCOMPARE(errors.count(), 1);                        // The warning
    QCOMPARE(errors.first().first().toInt(), static_cast<int>(GeoFenceManager::NotInVehicle));
    QCOMPARE(checked.last().first().toInt(), static_cast<int>(GeoFenceManager::CheckFailed));
    QCOMPARE(manager->polygons().count(), 1);
    QCOMPARE(manager->polygons().first().count(), 3);

    // The vehicle answers again: it has what was sent
    mockLink()->setMissionItemFailureMode(MockLinkMissionItemHandler::FailNone, MAV_MISSION_ACCEPTED);
    checked.clear();
    QTRY_VERIFY_WITH_TIMEOUT(!checked.isEmpty() || manager->checkVehicle(false), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(!checked.isEmpty(), 10000);
    QCOMPARE(checked.last().first().toInt(), static_cast<int>(GeoFenceManager::CheckSame));
    QCOMPARE(manager->polygons().count(), 1);
}

void GeoFenceUploadTest::_secondUploadIsAnswered()
{
    _connect();
    if (QTest::currentTestFailed()) {
        return;
    }
    GeoFenceManager *const manager = _vehicle->geoFenceManager();
    QSignalSpy sent(manager, &GeoFenceManager::sendComplete);
    QmlObjectListModel polygons;
    QmlObjectListModel circles;
    addTriangle(polygons);

    manager->sendToVehicle(QGeoCoordinate(), polygons, circles);
    QVERIFY(manager->inProgress());
    QCOMPARE(sent.count(), 0);
    manager->sendToVehicle(QGeoCoordinate(), polygons, circles);
    QCOMPARE(sent.count(), 1);
    QCOMPARE(sent.first().first().toBool(), true);

    // The first one goes on
    QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 2, 30000);
    QCOMPARE(sent.last().first().toBool(), false);
    QCOMPARE(manager->polygons().count(), 1);
}

void GeoFenceUploadTest::_loadDuringUploadIsAnswered()
{
    _connect();
    if (QTest::currentTestFailed()) {
        return;
    }
    GeoFenceManager *const manager = _vehicle->geoFenceManager();
    QSignalSpy sent(manager, &GeoFenceManager::sendComplete);
    QSignalSpy loaded(manager, &GeoFenceManager::loadComplete);
    QmlObjectListModel polygons;
    QmlObjectListModel circles;
    addTriangle(polygons);

    manager->sendToVehicle(QGeoCoordinate(), polygons, circles);
    manager->loadFromVehicle();
    QCOMPARE(loaded.count(), 1);
    QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 30000);
    QCOMPARE(sent.first().first().toBool(), false);
}

void GeoFenceUploadTest::_loadDuringLoadWaitsForIt()
{
    _connect();
    if (QTest::currentTestFailed()) {
        return;
    }
    GeoFenceManager *const manager = _vehicle->geoFenceManager();
    QSignalSpy loaded(manager, &GeoFenceManager::loadComplete);

    manager->loadFromVehicle();
    QVERIFY(manager->inProgress());
    manager->loadFromVehicle();
    QCOMPARE(loaded.count(), 0);
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 30000);
}

UT_REGISTER_TEST(GeoFenceUploadTest, TestLabel::Integration, TestLabel::Vehicle)
