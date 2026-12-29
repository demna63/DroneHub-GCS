#include "ParametersStallTest.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QRegularExpression>
#include <QtCore/QScopeGuard>
#include <QtCore/QTimer>
#include <QtTest/QSignalSpy>
#include <QtTest/QTest>

#include <algorithm>

#include "Fact.h"
#include "LinkInterface.h"
#include "MAVLinkProtocol.h"
#include "MavlinkSettings.h"
#include "MockLink.h"
#include "MultiVehicleManager.h"
#include "ParameterManager.h"
#include "QGCStateMachine.h"
#include "SettingsManager.h"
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
    ignoreLogMessage("Utilities.QGCStateMachine", QtWarningMsg, QRegularExpression("Timeout \"PARAM_REQUEST_READ:WaitForParamResponseState\""));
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

namespace {

/// The one parameter that the list has lost does not come when it is asked for either
void answerNoQuestion(Vehicle *vehicle, bool none)
{
    const SharedLinkInterfacePtr link = vehicle->vehicleLinkManager()->primaryLink().lock();
    if (MockLink *const mock = qobject_cast<MockLink *>(link.get())) {
        mock->setParamRequestReadFailureMode(none ? MockLink::FailParamRequestReadNoResponse : MockLink::FailParamRequestReadNone);
    }
}

/// Another ground station writes a parameter, with the value that it has already
void writeAsAnotherStation(Vehicle *vehicle)
{
    const SharedLinkInterfacePtr link = vehicle->vehicleLinkManager()->primaryLink().lock();
    const MockLink *const mock = qobject_cast<MockLink *>(link.get());
    if (!mock) {
        return;
    }
    mavlink_param_union_t value{};
    value.param_int32 = mock->paramValue(MAV_COMP_ID_AUTOPILOT1, QStringLiteral("SYS_AUTOSTART")).toInt();
    const char name[MAVLINK_MSG_PARAM_SET_FIELD_PARAM_ID_LEN] = "SYS_AUTOSTART";
    mavlink_message_t message{};
    (void) mavlink_msg_param_set_pack_chan(1, MAV_COMP_ID_MISSIONPLANNER, link->mavlinkChannel(), &message, vehicle->id(), MAV_COMP_ID_AUTOPILOT1, name, value.param_float, MAV_PARAM_TYPE_INT32);
    (void) vehicle->sendMessageOnLinkThreadSafe(link.get(), message);
}

QString warning(const Vehicle *vehicle)
{
    return vehicle->parameterManager()->property("loadWarning").toString();
}

}  // namespace

/// After five questions the app gives the parameter up and goes on. The user must see that until it has come, and the app asks on
void ParametersStallTest::_warningUntilTheMissingOneComes()
{
    const auto connection = connect(MultiVehicleManager::instance(), &MultiVehicleManager::vehicleAdded, this, [](Vehicle *vehicle) {
        answerNoQuestion(vehicle, true);
    });
    _connectMockLink(MAV_AUTOPILOT_PX4, MockConfiguration::FailMissingParamOnInitialRequest);
    (void) disconnect(connection);
    if (QTest::currentTestFailed()) {
        return;
    }
    const ParameterManager *const parameters = _vehicle->parameterManager();
    QVERIFY(parameters->parametersReady());
    QVERIFY(parameters->missingParameters());
    QVERIFY(!warning(_vehicle).isEmpty());

    QTest::qWait(6000);     // longer than one period of the tests
    QVERIFY(!warning(_vehicle).isEmpty());
    QVERIFY(parameters->missingParameters());

    answerNoQuestion(_vehicle, false);
    QTRY_VERIFY_WITH_TIMEOUT(warning(_vehicle).isEmpty(), TestTimeout::longMs());
    QVERIFY(!parameters->missingParameters());
}

/// Another station writes a parameter again and again, so the load does not come to its end, and the missing one does not come
void ParametersStallTest::_connectedWithoutTheMissingOne()
{
    QTimer station;
    station.setInterval(100);
    const auto connection = connect(MultiVehicleManager::instance(), &MultiVehicleManager::vehicleAdded, &station, [&station](Vehicle *vehicle) {
        answerNoQuestion(vehicle, true);
        (void) connect(&station, &QTimer::timeout, vehicle, [vehicle] { writeAsAnotherStation(vehicle); });
        station.start();
    });
    _connectMockLink(MAV_AUTOPILOT_PX4, MockConfiguration::FailMissingParamOnInitialRequest);
    (void) disconnect(connection);
    if (QTest::currentTestFailed()) {
        return;
    }
    QVERIFY(_vehicle->isInitialConnectComplete());
    QVERIFY(!_vehicle->parameterManager()->parametersReady());
    QVERIFY(!warning(_vehicle).isEmpty());

    answerNoQuestion(_vehicle, false);      // the station goes on
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->parameterManager()->parametersReady(), TestTimeout::longMs());
    QVERIFY(!_vehicle->parameterManager()->missingParameters());
    QVERIFY(warning(_vehicle).isEmpty());
}

/// The vehicle does not answer the question for the list at all
void ParametersStallTest::_noAnswerToTheList()
{
    _connectMockLink(MAV_AUTOPILOT_PX4, MockConfiguration::FailParamNoResponseToRequestList);
    if (QTest::currentTestFailed()) {
        return;
    }
    QVERIFY(_vehicle->isInitialConnectComplete());
    QVERIFY(!_vehicle->parameterManager()->parametersReady());
    QVERIFY(!warning(_vehicle).isEmpty());

    // It asks on
    QSignalSpy given(_vehicle->parameterManager(), &ParameterManager::initialParametersRequestFailed);
    QTRY_VERIFY_WITH_TIMEOUT(given.count() >= 1, TestTimeout::longMs());
    QVERIFY(!warning(_vehicle).isEmpty());
}

/// The list has never come, and the vehicle moves to a link that loads no parameters. That ends the load, once and not in each period
void ParametersStallTest::_readyOnceOnHighLatencyLink()
{
    _connectMockLink(MAV_AUTOPILOT_PX4, MockConfiguration::FailParamNoResponseToRequestList);
    if (QTest::currentTestFailed()) {
        return;
    }
    QVERIFY(!_vehicle->parameterManager()->parametersReady());

    QSignalSpy ready(_vehicle->parameterManager(), &ParameterManager::parametersReadyChanged);
    const SharedLinkInterfacePtr link = _vehicle->vehicleLinkManager()->primaryLink().lock();
    QVERIFY(link);
    link->linkConfiguration()->setHighLatency(true);
    QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 1, TestTimeout::longMs());
    QTest::qWait(10000);    // more than two periods of the tests
    QCOMPARE(ready.count(), 1);
}

namespace {

MockLink *simulated(Vehicle *vehicle)
{
    const SharedLinkInterfacePtr link = vehicle->vehicleLinkManager()->primaryLink().lock();
    return qobject_cast<MockLink *>(link.get());
}

/// The link that the vehicle has becomes one of high latency, or is no longer one
void setHighLatency(Vehicle *vehicle, bool highLatency)
{
    simulated(vehicle)->linkConfiguration()->setHighLatency(highLatency);
    emit vehicle->vehicleLinkManager()->primaryLinkChanged();
}

/// QGC also asks for single parameters while the list comes. Those requests go on for a moment after the list is complete
bool noOpenRequest(Vehicle *vehicle)
{
    const QList<QGCStateMachine *> requests = vehicle->parameterManager()->findChildren<QGCStateMachine *>();
    return std::none_of(requests.cbegin(), requests.cend(), [](const QGCStateMachine *request) { return request->isRunning(); });
}

int questions(Vehicle *vehicle)
{
    return simulated(vehicle)->receivedMavlinkMessageCount(MAVLINK_MSG_ID_PARAM_REQUEST_READ)
           + simulated(vehicle)->receivedMavlinkMessageCount(MAVLINK_MSG_ID_PARAM_REQUEST_LIST);
}

/// After it has connected QGC asks for the gimbal a few times, once with each heartbeat. A command without an answer because the test
/// takes the link away would be warned of. True when the vehicle has got no command for longer than two heartbeats
bool noMoreCommands(Vehicle *vehicle)
{
    const auto commands = [vehicle] { return simulated(vehicle)->receivedMavlinkMessageCount(MAVLINK_MSG_ID_COMMAND_LONG); };
    QElapsedTimer all, quiet;
    all.start();
    quiet.start();
    for (int before = commands(); quiet.elapsed() < 2500; QTest::qWait(50)) {
        if (all.hasExpired(20000)) {
            return false;
        }
        if (const int now = commands(); now != before) {
            before = now;
            quiet.start();
        }
    }
    return true;
}

}  // namespace

/// Each byte of a high latency link costs money and time: the missing ones have to wait until there is another link
void ParametersStallTest::_noQuestionsOnHighLatencyLink()
{
    const auto connection = connect(MultiVehicleManager::instance(), &MultiVehicleManager::vehicleAdded, this, [](Vehicle *vehicle) {
        answerNoQuestion(vehicle, true);
    });
    _connectMockLink(MAV_AUTOPILOT_PX4, MockConfiguration::FailMissingParamOnInitialRequest);
    (void) disconnect(connection);
    if (QTest::currentTestFailed()) {
        return;
    }
    QVERIFY(_vehicle->parameterManager()->missingParameters());

    setHighLatency(_vehicle, true);
    simulated(_vehicle)->clearReceivedMavlinkMessageCounts();
    QTest::qWait(10000);    // more than two periods of the tests
    QCOMPARE(questions(_vehicle), 0);
    QVERIFY(!warning(_vehicle).isEmpty());
}

void ParametersStallTest::_listAgainAfterHighLatencyLink_data()
{
    QTest::addColumn<bool>("listCame");
    QTest::newRow("one is missing") << true;
    QTest::newRow("the list has never come") << false;
}

/// Much can have changed until the vehicle has a usual link again, so the app asks for the whole list
void ParametersStallTest::_listAgainAfterHighLatencyLink()
{
    QFETCH(bool, listCame);

    const auto connection = connect(MultiVehicleManager::instance(), &MultiVehicleManager::vehicleAdded, this, [](Vehicle *vehicle) {
        answerNoQuestion(vehicle, true);
    });
    _connectMockLink(MAV_AUTOPILOT_PX4, listCame ? MockConfiguration::FailMissingParamOnInitialRequest : MockConfiguration::FailParamNoResponseToRequestList);
    (void) disconnect(connection);
    if (QTest::currentTestFailed()) {
        return;
    }
    const ParameterManager *const parameters = _vehicle->parameterManager();
    setHighLatency(_vehicle, true);
    QTRY_VERIFY_WITH_TIMEOUT(parameters->parametersReady(), TestTimeout::longMs());

    simulated(_vehicle)->clearReceivedMavlinkMessageCounts();
    setHighLatency(_vehicle, false);
    QTRY_VERIFY_WITH_TIMEOUT(simulated(_vehicle)->receivedMavlinkMessageCount(MAVLINK_MSG_ID_PARAM_REQUEST_LIST) > 0, TestTimeout::longMs());
    if (listCame) {
        answerNoQuestion(_vehicle, false);
        QTRY_VERIFY_WITH_TIMEOUT(warning(_vehicle).isEmpty(), TestTimeout::longMs());
        QVERIFY(!parameters->missingParameters());
        QTRY_VERIFY_WITH_TIMEOUT(noOpenRequest(_vehicle), TestTimeout::longMs());
    } else {
        QVERIFY(!warning(_vehicle).isEmpty());
    }
}

/// The high latency link has ended the load without the parameters. When they come on the next usual link, the app must hear that they
/// are ready once more: what it read before were no values of the vehicle
void ParametersStallTest::_readyAgainAfterHighLatencyLink()
{
    // Another station keeps the first load from its end, see _connectedWithoutTheMissingOne
    QTimer station;
    station.setInterval(100);
    const auto connection = connect(MultiVehicleManager::instance(), &MultiVehicleManager::vehicleAdded, &station, [&station](Vehicle *vehicle) {
        answerNoQuestion(vehicle, true);
        (void) connect(&station, &QTimer::timeout, vehicle, [vehicle] { writeAsAnotherStation(vehicle); });
        station.start();
    });
    _connectMockLink(MAV_AUTOPILOT_PX4, MockConfiguration::FailMissingParamOnInitialRequest);
    (void) disconnect(connection);
    if (QTest::currentTestFailed()) {
        return;
    }
    const ParameterManager *const parameters = _vehicle->parameterManager();
    QVERIFY(!parameters->parametersReady());

    QSignalSpy ready(parameters, &ParameterManager::parametersReadyChanged);
    setHighLatency(_vehicle, true);
    station.stop();
    QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 1, TestTimeout::longMs());
    QVERIFY(parameters->missingParameters());

    answerNoQuestion(_vehicle, false);
    setHighLatency(_vehicle, false);
    QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 2, TestTimeout::longMs());
    QVERIFY(ready.at(1).at(0).toBool());
    QVERIFY(!parameters->missingParameters());
    QVERIFY(warning(_vehicle).isEmpty());
    QTest::qWait(6000);     // longer than one period of the tests
    QCOMPARE(ready.count(), 2);
    QTRY_VERIFY_WITH_TIMEOUT(noOpenRequest(_vehicle), TestTimeout::longMs());
}

void ParametersStallTest::_noListWhileArmed_data()
{
    QTest::addColumn<bool>("listCame");
    QTest::newRow("one is missing") << true;
    QTest::newRow("the list has never come") << false;
}

/// The user wants no download in flight: after a high latency link the list has to wait until the vehicle is disarmed
void ParametersStallTest::_noListWhileArmed()
{
    QFETCH(bool, listCame);

    Fact *const noDownload = SettingsManager::instance()->mavlinkSettings()->noInitialDownloadWhenFlying();
    const auto restore = qScopeGuard([noDownload, before = noDownload->rawValue()] { noDownload->setRawValue(before); });
    noDownload->setRawValue(true);
    const auto connection = connect(MultiVehicleManager::instance(), &MultiVehicleManager::vehicleAdded, this, [](Vehicle *vehicle) {
        answerNoQuestion(vehicle, true);
    });
    _connectMockLink(MAV_AUTOPILOT_PX4, listCame ? MockConfiguration::FailMissingParamOnInitialRequest : MockConfiguration::FailParamNoResponseToRequestList);
    (void) disconnect(connection);
    if (QTest::currentTestFailed()) {
        return;
    }
    simulated(_vehicle)->setArmed(true);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->armed(), TestTimeout::longMs());
    setHighLatency(_vehicle, true);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->parameterManager()->parametersReady(), TestTimeout::longMs());

    simulated(_vehicle)->clearReceivedMavlinkMessageCounts();
    setHighLatency(_vehicle, false);
    QTest::qWait(6000);     // longer than one period of the tests
    QVERIFY(_vehicle->armed());
    QCOMPARE(simulated(_vehicle)->receivedMavlinkMessageCount(MAVLINK_MSG_ID_PARAM_REQUEST_LIST), 0);
    QCOMPARE(simulated(_vehicle)->hashCheckRequestCount(), 0);

    simulated(_vehicle)->setArmed(false);
    QTRY_VERIFY_WITH_TIMEOUT(simulated(_vehicle)->receivedMavlinkMessageCount(MAVLINK_MSG_ID_PARAM_REQUEST_LIST) > 0, TestTimeout::longMs());
    QVERIFY(!_vehicle->armed());
    if (listCame) {
        answerNoQuestion(_vehicle, false);
        QTRY_VERIFY_WITH_TIMEOUT(warning(_vehicle).isEmpty(), TestTimeout::longMs());
        QVERIFY(!_vehicle->parameterManager()->missingParameters());
        QTRY_VERIFY_WITH_TIMEOUT(noOpenRequest(_vehicle), TestTimeout::longMs());
    }
}

void ParametersStallTest::_unansweredListNotAgainWhileArmed_data()
{
    QTest::addColumn<bool>("downloadInFlight");
    QTest::newRow("no download in flight") << false;
    QTest::newRow("the user allows it") << true;
}

/// The vehicle has not answered the question for the list and is armed now. When the user wants no download in flight, the question
/// has to wait until it is disarmed, and comes then without waiting for the end of a period
void ParametersStallTest::_unansweredListNotAgainWhileArmed()
{
    QFETCH(bool, downloadInFlight);

    Fact *const noDownload = SettingsManager::instance()->mavlinkSettings()->noInitialDownloadWhenFlying();
    const auto restore = qScopeGuard([noDownload, before = noDownload->rawValue()] { noDownload->setRawValue(before); });
    noDownload->setRawValue(!downloadInFlight);
    _connectMockLink(MAV_AUTOPILOT_PX4, MockConfiguration::FailParamNoResponseToRequestList);
    if (QTest::currentTestFailed()) {
        return;
    }
    const auto lists = [this] { return simulated(_vehicle)->receivedMavlinkMessageCount(MAVLINK_MSG_ID_PARAM_REQUEST_LIST); };
    simulated(_vehicle)->setArmed(true);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->armed(), TestTimeout::longMs());
    QTest::qWait(100);      // what is on its way arrives
    simulated(_vehicle)->clearReceivedMavlinkMessageCounts();
    QTest::qWait(10000);    // more than two periods of the tests
    QVERIFY(_vehicle->armed());
    QVERIFY(!warning(_vehicle).isEmpty());
    if (downloadInFlight) {
        QVERIFY(lists() > 0);
        return;
    }
    QCOMPARE(lists(), 0);
    QCOMPARE(simulated(_vehicle)->hashCheckRequestCount(), 0);

    simulated(_vehicle)->setArmed(false);
    QTRY_VERIFY_WITH_TIMEOUT(!_vehicle->armed(), TestTimeout::longMs());
    QTRY_VERIFY_WITH_TIMEOUT(lists() > 0, 1000);
}

/// The vehicle is armed while the first question for the list is repeated. The rest of the repetitions has to wait, too, and the
/// connection goes on without them
void ParametersStallTest::_retriesEndWhenArmed()
{
    Fact *const noDownload = SettingsManager::instance()->mavlinkSettings()->noInitialDownloadWhenFlying();
    const auto restore = qScopeGuard([noDownload, before = noDownload->rawValue()] { noDownload->setRawValue(before); });
    noDownload->setRawValue(true);

    const auto lists = [](Vehicle *vehicle) { return simulated(vehicle)->receivedMavlinkMessageCount(MAVLINK_MSG_ID_PARAM_REQUEST_LIST); };
    int whenArmed = -1;
    QTimer watch;
    watch.setInterval(10);
    const auto connection = connect(MultiVehicleManager::instance(), &MultiVehicleManager::vehicleAdded, &watch, [&](Vehicle *vehicle) {
        (void) connect(&watch, &QTimer::timeout, vehicle, [&, vehicle] {
            if (lists(vehicle) > 0) {
                watch.stop();
                simulated(vehicle)->setArmed(true);
            }
        });
        (void) connect(vehicle, &Vehicle::armedChanged, &watch, [&, vehicle](bool armed) {
            if (armed) {
                whenArmed = lists(vehicle);
            }
        });
        watch.start();
    });
    _connectMockLink(MAV_AUTOPILOT_PX4, MockConfiguration::FailParamNoResponseToRequestList);
    (void) disconnect(connection);
    if (QTest::currentTestFailed()) {
        return;
    }
    QVERIFY(_vehicle->isInitialConnectComplete());
    QVERIFY(_vehicle->armed());
    QVERIFY2((whenArmed > 0) && (whenArmed <= ParameterManager::kMaxInitialRequestListRetry), qPrintable(QStringLiteral("armed too late: after %1 questions").arg(whenArmed)));
    QTest::qWait(3000);     // longer than all the repetitions
    QCOMPARE(lists(_vehicle), whenArmed);
    QVERIFY(!warning(_vehicle).isEmpty());
}

/// While the link is lost nothing can come. That says nothing about the parameters
void ParametersStallTest::_lostLinkIsNotSilence()
{
    _connectMockLink(MAV_AUTOPILOT_PX4, MockConfiguration::FailParamNoResponseToRequestList);
    if (QTest::currentTestFailed()) {
        return;
    }
    QVERIFY(noMoreCommands(_vehicle));
    ParameterManager *const parameters = _vehicle->parameterManager();
    QSignalSpy stalled(parameters, &ParameterManager::loadStalled);
    MockLink *const mock = simulated(_vehicle);
    parameters->refreshAllParameters();     // the periods begin anew
    mock->setCommLost(true);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->vehicleLinkManager()->communicationLost(), 7000);
    QTest::qWait(10000);    // more than two periods of the tests
    QCOMPARE(stalled.count(), 0);

    mock->setCommLost(false);
    QTRY_COMPARE_WITH_TIMEOUT(stalled.count(), 1, TestTimeout::longMs());
}

/// The app has gone on already, there is nothing more to end
void ParametersStallTest::_stalledOnlyOnce()
{
    _connectMockLink(MAV_AUTOPILOT_PX4, MockConfiguration::FailParamNoResponseToRequestList);
    if (QTest::currentTestFailed()) {
        return;
    }
    QSignalSpy stalled(_vehicle->parameterManager(), &ParameterManager::loadStalled);
    _vehicle->parameterManager()->refreshAllParameters();
    QTRY_COMPARE_WITH_TIMEOUT(stalled.count(), 1, TestTimeout::longMs());
    QTest::qWait(6000);     // longer than one period of the tests
    QCOMPARE(stalled.count(), 1);
}
