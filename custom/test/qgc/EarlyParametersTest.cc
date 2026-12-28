#include "EarlyParametersTest.h"

#include <QtCore/QRegularExpression>
#include <QtTest/QTest>

#include "LinkInterface.h"
#include "MAVLinkProtocol.h"
#include "MockLink.h"
#include "MultiVehicleManager.h"
#include "ParameterManager.h"
#include "Vehicle.h"
#include "VehicleLinkManager.h"

UT_REGISTER_TEST(EarlyParametersTest, TestLabel::Integration, TestLabel::Vehicle)

void EarlyParametersTest::init()
{
    VehicleTestManualConnect::init();
    // Said by the simulated vehicle and by the request that it does not answer, not by what is tested here
    ignoreLogMessage("ComponentInformation.CompInfoGeneral", QtWarningMsg, QRegularExpression("schema validation"));
    ignoreLogMessage("API.QGCApplication.AppMessage", QtDebugMsg, QRegularExpression("showAppMessage"));
    ignoreLogMessage("Utilities.StateMachine.RetryableRequestMessageState", QtWarningMsg, QRegularExpression("Max retries exhausted"));
    ignoreLogMessage("default", QtInfoMsg, QRegularExpression("."));
}

void EarlyParametersTest::_connectionIsCompleted_data()
{
    QTest::addColumn<bool>("early");
    QTest::addColumn<bool>("all");
    QTest::newRow("none is early") << false << false;
    // PX4 sends a parameter by itself when it has changed, for example CAL_BARO0_OFF some seconds after its start
    QTest::newRow("one that has changed") << true << false;
    QTest::newRow("all, for another ground station on the same link") << true << true;
}

/// The app loaded the parameters at once and before its own turn for them came, then waited for ever for the end of the load (#153)
void EarlyParametersTest::_connectionIsCompleted()
{
    QFETCH(bool, early);
    QFETCH(bool, all);

    // As soon as the vehicle is there, somebody else asks it. The app hears the answer
    const auto connection = connect(MultiVehicleManager::instance(), &MultiVehicleManager::vehicleAdded, this, [early, all](Vehicle *vehicle) {
        const SharedLinkInterfacePtr link = vehicle->vehicleLinkManager()->primaryLink().lock();
        if (!early || !link) {
            return;
        }
        mavlink_message_t message{};
        if (all) {
            (void) mavlink_msg_param_request_list_pack_chan(1, MAV_COMP_ID_MISSIONPLANNER, link->mavlinkChannel(), &message, vehicle->id(), MAV_COMP_ID_ALL);
        } else {
            const char byIndex[MAVLINK_MSG_PARAM_REQUEST_READ_FIELD_PARAM_ID_LEN] = {};
            (void) mavlink_msg_param_request_read_pack_chan(1, MAV_COMP_ID_MISSIONPLANNER, link->mavlinkChannel(), &message, vehicle->id(), MAV_COMP_ID_AUTOPILOT1, byIndex, 0);
        }
        (void) vehicle->sendMessageOnLinkThreadSafe(link.get(), message);
    });
    // Before the parameters the app asks for the version. Without an answer it asks again, so it takes longer until their turn comes
    _connectMockLink(MAV_AUTOPILOT_PX4, MockConfiguration::FailInitialConnectRequestMessageAutopilotVersionLost);
    (void) disconnect(connection);
    if (QTest::currentTestFailed()) {
        return;
    }
    QVERIFY(_vehicle->isInitialConnectComplete());
    QVERIFY(_vehicle->parameterManager()->parametersReady());
    QVERIFY(!_vehicle->parameterManager()->missingParameters());
}
