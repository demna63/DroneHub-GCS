#include "ParametersStallTest.h"

#include <QtCore/QRegularExpression>
#include <QtCore/QTimer>
#include <QtTest/QTest>

#include "LinkInterface.h"
#include "MAVLinkProtocol.h"
#include "MockLink.h"
#include "MultiVehicleManager.h"
#include "ParameterManager.h"
#include "Vehicle.h"
#include "VehicleLinkManager.h"

UT_REGISTER_TEST(ParametersStallTest, TestLabel::Integration, TestLabel::Vehicle)

void ParametersStallTest::init()
{
    VehicleTestManualConnect::init();
    // Said by the simulated vehicle and by the requests that it does not answer, not by what is tested here
    ignoreLogMessage("ComponentInformation.CompInfoGeneral", QtWarningMsg, QRegularExpression("schema validation"));
    ignoreLogMessage("API.QGCApplication.AppMessage", QtDebugMsg, QRegularExpression("showAppMessage"));
    ignoreLogMessage("Utilities.StateMachine.RetryableRequestMessageState", QtWarningMsg, QRegularExpression("Max retries exhausted"));
    ignoreLogMessage("default", QtInfoMsg, QRegularExpression("."));
}

/// "Refresh" of the parameters before the connection has come to them: that load is over first, and its end is said only once
void ParametersStallTest::_loadedBeforeItsTurn()
{
    const auto connection = connect(MultiVehicleManager::instance(), &MultiVehicleManager::vehicleAdded, this, [](Vehicle *vehicle) {
        vehicle->parameterManager()->refreshAllParameters();
    });
    // Without an answer to the question for the version it takes longer until the turn of the parameters comes
    _connectMockLink(MAV_AUTOPILOT_PX4, MockConfiguration::FailInitialConnectRequestMessageAutopilotVersionLost);
    (void) disconnect(connection);
    if (QTest::currentTestFailed()) {
        return;
    }
    QVERIFY(_vehicle->isInitialConnectComplete());
    QVERIFY(_vehicle->parameterManager()->parametersReady());
}

void ParametersStallTest::_missingOneWhileOthersCome_data()
{
    QTest::addColumn<bool>("others");
    QTest::newRow("silence after the list") << false;
    QTest::newRow("another ground station reads one again and again") << true;
}

/// One parameter of the list is lost. Every parameter that comes puts off the question for the missing one, also one that is
/// there already
void ParametersStallTest::_missingOneWhileOthersCome()
{
    QFETCH(bool, others);

    QTimer station;
    station.setInterval(100);
    const auto connection = connect(MultiVehicleManager::instance(), &MultiVehicleManager::vehicleAdded, &station, [&station, others](Vehicle *vehicle) {
        if (!others) {
            return;
        }
        (void) connect(&station, &QTimer::timeout, vehicle, [vehicle] {
            const SharedLinkInterfacePtr link = vehicle->vehicleLinkManager()->primaryLink().lock();
            if (!link) {
                return;
            }
            mavlink_message_t message{};
            const char byIndex[MAVLINK_MSG_PARAM_REQUEST_READ_FIELD_PARAM_ID_LEN] = {};
            (void) mavlink_msg_param_request_read_pack_chan(1, MAV_COMP_ID_MISSIONPLANNER, link->mavlinkChannel(), &message, vehicle->id(), MAV_COMP_ID_AUTOPILOT1, byIndex, 0);
            (void) vehicle->sendMessageOnLinkThreadSafe(link.get(), message);
        });
        station.start();
    });
    _connectMockLink(MAV_AUTOPILOT_PX4, MockConfiguration::FailMissingParamOnInitialRequest);
    (void) disconnect(connection);
    station.stop();
    if (QTest::currentTestFailed()) {
        return;
    }
    QVERIFY(_vehicle->isInitialConnectComplete());
    QVERIFY(_vehicle->parameterManager()->parametersReady());
    QVERIFY(!_vehicle->parameterManager()->missingParameters());
}
