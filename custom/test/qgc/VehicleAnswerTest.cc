#include "VehicleAnswerTest.h"

#include "Fact.h"
#include "FactMetaData.h"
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

UT_REGISTER_TEST(VehicleAnswerTest, TestLabel::Integration, TestLabel::Vehicle)
