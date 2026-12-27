#include "LostVehiclesTest.h"

#include "LostVehicles.h"
#include "MockLink.h"
#include "QmlObjectListModel.h"
#include "Vehicle.h"

void LostVehiclesTest::init()
{
    VehicleTestManualConnect::init();
    // Said by the simulated vehicle, not by what is tested here
    ignoreLogMessage("ComponentInformation.CompInfoGeneral", QtWarningMsg, QRegularExpression("schema validation"));
    ignoreLogMessage("API.QGCApplication.AppMessage", QtDebugMsg, QRegularExpression("showAppMessage"));
    ignoreLogMessage("default", QtInfoMsg, QRegularExpression("."));
}

void LostVehiclesTest::_connectAndArm()
{
    _connectMockLink(MAV_AUTOPILOT_PX4);
    QVERIFY(_vehicle);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->coordinate().isValid(), 10000);
    _vehicle->setArmed(true, false);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->armed(), 10000);
}

void LostVehiclesTest::_armedVehicleStaysOnTheMap()
{
    LostVehicles lost;
    lost.init();
    _connectAndArm();
    if (QTest::currentTestFailed()) {
        return;
    }
    QCOMPARE(lost.vehicles()->count(), 0);
    const int id = _vehicle->id();
    const QGeoCoordinate place = _vehicle->coordinate();

    _disconnectMockLink();

    QCOMPARE(lost.vehicles()->count(), 1);
    QVERIFY(lost.alert());
    const LostVehicle *const vehicle = lost.vehicles()->value<LostVehicle*>(0);
    QVERIFY(vehicle);
    QCOMPARE(vehicle->vehicleId(), id);
    QVERIFY(vehicle->coordinate().distanceTo(place) < 100);
    QVERIFY(!vehicle->time().isEmpty());

    lost.acknowledge();
    QVERIFY(!lost.alert());
    QCOMPARE(lost.vehicles()->count(), 1);
    lost.show();
    QVERIFY(lost.alert());
}

void LostVehiclesTest::_disarmedVehicleLeavesNothing()
{
    LostVehicles lost;
    lost.init();
    _connectMockLink(MAV_AUTOPILOT_PX4);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->coordinate().isValid(), 10000);
    QVERIFY(!_vehicle->armed());
    _disconnectMockLink();
    QCOMPARE(lost.vehicles()->count(), 0);
    QVERIFY(!lost.alert());
}

void LostVehiclesTest::_comesBack()
{
    LostVehicles lost;
    lost.init();
    _connectAndArm();
    if (QTest::currentTestFailed()) {
        return;
    }
    const int id = _vehicle->id();
    _disconnectMockLink();
    QCOMPARE(lost.vehicles()->count(), 1);

    _connectMockLink(MAV_AUTOPILOT_PX4);
    if (_vehicle->id() != id) {
        QSKIP("MockLink gave the vehicle another id");
    }
    QTRY_COMPARE_WITH_TIMEOUT(lost.vehicles()->count(), 0, 10000);
    QVERIFY(!lost.alert());
}

void LostVehiclesTest::_clear()
{
    LostVehicles lost;
    lost.init();
    _connectAndArm();
    if (QTest::currentTestFailed()) {
        return;
    }
    _disconnectMockLink();
    lost.clear();
    QCOMPARE(lost.vehicles()->count(), 0);
    QVERIFY(!lost.alert());
}

UT_REGISTER_TEST(LostVehiclesTest, TestLabel::Integration, TestLabel::Vehicle)
