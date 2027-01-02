#include "ParameterTransferTest.h"

#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtTest/QSignalSpy>
#include <QtTest/QTest>

#include <memory>
#include <vector>

#include "Fact.h"
#include "LinkLossMonitor.h"
#include "McpProtocol.h"
#include "McpTools.h"
#include "MockLink.h"
#include "MultiVehicleManager.h"
#include "ParameterManager.h"
#include "ParameterTransfer.h"
#include "PlanDraft.h"
#include "PlanSafety.h"
#include "StagedParameters.h"
#include "Vehicle.h"
#include "VehicleLinkManager.h"

UT_REGISTER_TEST(ParameterTransferTest, TestLabel::Integration, TestLabel::Vehicle)

namespace {

using State = ParameterTransfer::State;
using News = ParameterTransfer::News;
using List = ParameterTransfer::List;
constexpr int kAutopilot = MAV_COMP_ID_AUTOPILOT1;

/// Keeps what it is asked, and the test answers
struct Kept final : ParameterTransfer
{
    struct Write { QString name; Value value; std::function<void(const std::optional<Value> &, const QString &)> reply; };

    Kept() { setInstance(this); }
    ~Kept() override { setInstance(nullptr); }
    void watch(int, QObject *, std::function<void(const News &)> to) override { news = std::move(to); }
    void load(int, From from) override
    {
        loads.push_back(from);
        if (atOnce) {
            (void) QMetaObject::invokeMethod(qApp, [this]() { news(first); }, Qt::QueuedConnection);
        }
    }
    void read(int, const QString &name, QObject *, std::function<void(const std::optional<Value> &, const QString &)> reply) override
    {
        reads << name;
        readReply = std::move(reply);
    }
    void write(int, const QString &name, const Value &value, When, QObject *, std::function<void(const std::optional<Value> &, const QString &)> reply) override
    {
        writes.push_back({name, value, std::move(reply)});
    }

    std::function<void(const News &)> news;
    std::vector<From> loads;
    QStringList reads;
    std::function<void(const std::optional<Value> &, const QString &)> readReply;
    std::vector<Write> writes;
    bool atOnce = true;
    News first;                 ///< the answer to load() while atOnce
};
std::unique_ptr<Kept> transfer;

ParameterTransfer::Value whole(int value) { return {MAV_PARAM_TYPE_INT32, QVariant(qint32(value))}; }
ParameterTransfer::Value real(float value) { return {MAV_PARAM_TYPE_REAL32, QVariant(value)}; }

News newsOf(State state, bool all, const std::optional<List> &list = {}, const QString &why = {}, int count = 3)
{
    News news;
    news.state = state;
    news.whole = all;
    news.count = count;
    news.list = list;
    news.why = why;
    return news;
}
/// SYS_AUTOSTART and SYS_AUTOCONFIG are looked at by the app itself
List threeOf(int autostart = 4001) { return {{"SYS_AUTOSTART", whole(autostart)}, {"SYS_AUTOCONFIG", whole(0)}, {"MPC_XY_CRUISE", real(5.f)}}; }

}  // namespace

void ParameterTransferTest::init()
{
    VehicleTestManualConnect::init();
    ignoreLogMessage("ComponentInformation.CompInfoGeneral", QtWarningMsg, QRegularExpression("schema validation"));
    ignoreLogMessage("default", QtInfoMsg, QRegularExpression("."));
    // The app looks for some that this short list does not have, and what the user reads of a failure is looked at in the cases
    ignoreLogMessage("API.QGCApplication.AppMessage", QtDebugMsg, QRegularExpression("showAppMessage|Parameters are missing"));
    ignoreLogMessage("API.QGCApplication", QtWarningMsg, QRegularExpression("."));
    transfer = std::make_unique<Kept>();
    transfer->first = newsOf(State::Complete, true, threeOf());
}

void ParameterTransferTest::cleanup()
{
    VehicleTestManualConnect::cleanup();
    transfer.reset();
}

/// Complete, perhaps old, and complete again. The pages stay open meanwhile
void ParameterTransferTest::_threeStates()
{
    _connectMockLink(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    QCOMPARE(int(transfer->loads.size()), 1);
    QVERIFY(transfer->loads.front() == ParameterTransfer::From::VehicleOrStore);
    QVERIFY(manager->parametersReady() && manager->parametersCurrent() && !manager->missingParameters());
    QCOMPARE(manager->loadWarning(), QString());
    QCOMPARE(manager->parameterNames(kAutopilot), threeOf().keys());
    Fact *const cruise = manager->getParameter(kAutopilot, "MPC_XY_CRUISE");

    QSignalSpy ready(manager, &ParameterManager::parametersReadyChanged);
    QSignalSpy current(manager, &ParameterManager::parametersCurrentChanged);
    QSignalSpy warning(manager, &ParameterManager::loadWarningChanged);
    transfer->news(newsOf(State::Outdated, true, threeOf(), "it was lost"));
    QVERIFY(manager->parametersReady() && !manager->parametersCurrent() && !manager->missingParameters());
    QVERIFY(manager->loadWarning().contains("may be old") && manager->loadWarning().contains("it was lost"));
    QCOMPARE(current.count(), 1);
    QCOMPARE(warning.count(), 1);

    News loading = newsOf(State::Loading, true);
    loading.known = 1;
    transfer->news(loading);
    QVERIFY(!manager->parametersCurrent());
    QVERIFY(manager->loadWarning().contains("may be old"));
    QVERIFY(qAbs(manager->loadProgress() - 1. / 3) < 1e-6);

    List other = threeOf();
    other["MPC_XY_CRUISE"] = real(7.5f);
    transfer->news(newsOf(State::Complete, true, other));
    QVERIFY(manager->parametersCurrent());
    QCOMPARE(manager->loadWarning(), QString());
    QCOMPARE(manager->loadProgress(), 0.);
    QCOMPARE(manager->getParameter(kAutopilot, "MPC_XY_CRUISE"), cruise);
    QCOMPARE(cruise->rawValue().toFloat(), 7.5f);
    QCOMPARE(ready.count(), 0);         // Setup would begin anew
    QVERIFY(transfer->writes.empty());
}

void ParameterTransferTest::_partThenWhole()
{
    List part = threeOf();
    (void) part.remove("MPC_XY_CRUISE");
    transfer->first = newsOf(State::Incomplete, false, part, "some have not come");
    _connectMockLink(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    QVERIFY(manager->parametersReady() && !manager->parametersCurrent() && manager->missingParameters());
    QVERIFY(manager->loadWarning().contains("2 of 3") && manager->loadWarning().contains("some have not come"));

    QSignalSpy missing(manager, &ParameterManager::missingParametersChanged);
    transfer->news(newsOf(State::Complete, true, threeOf()));
    QVERIFY(manager->parametersCurrent() && !manager->missingParameters());
    QCOMPARE(missing.count(), 1);
    QVERIFY(manager->parameterExists(kAutopilot, "MPC_XY_CRUISE"));
}

/// "Any inclusion area is enough" lets a plan pass that the vehicle may not fly any more, when somebody has changed it meanwhile
void ParameterTransferTest::_oldOnesAreNotBelieved()
{
    List list = threeOf();
    list["FENCE_OPTIONS"] = whole(2);
    transfer->first = newsOf(State::Complete, true, list, {}, 4);
    _connectMockLink(MAV_AUTOPILOT_ARDUPILOTMEGA);
    QVERIFY(!QTest::currentTestFailed());
    QVERIFY(_vehicle->parameterManager()->parametersCurrent());
    QVERIFY(PlanSafety::anyInclusion(_vehicle));
    transfer->news(newsOf(State::Outdated, true, list, "it was lost", 4));
    QVERIFY(!PlanSafety::anyInclusion(_vehicle));
    transfer->news(newsOf(State::Complete, true, list, {}, 4));
    QVERIFY(PlanSafety::anyInclusion(_vehicle));
}

/// To a program that reads them through the app (MCP)
void ParameterTransferTest::_oldOnesAreSaidToBeOld()
{
    _connectMockLink(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    const ParameterManager *const manager = _vehicle->parameterManager();
    QJsonObject state = McpTools::parametersState(manager);
    QCOMPARE(state.value("parameters_loaded").toBool(), true);
    QCOMPARE(state.value("parameters_current").toBool(), true);
    QVERIFY(!state.contains("parameters_warning"));
    transfer->news(newsOf(State::Outdated, true, threeOf(), "it was lost"));
    state = McpTools::parametersState(manager);
    QCOMPARE(state.value("parameters_loaded").toBool(), true);
    QCOMPARE(state.value("parameters_current").toBool(), false);
    QVERIFY(state.value("parameters_warning").toString().contains("it was lost"));
}

/// Not only the status: a program may ask for a parameter alone, or suggest a value
void ParameterTransferTest::_everyAnswerSaysIt()
{
    _connectMockLink(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    StagedParameters staged;
    staged.init();
    PlanDraft draft;
    const LinkLossMonitor linkLoss;
    McpTools tools(&staged, &draft, &linkLoss);
    McpProtocol protocol{QString(), QString()};
    QFile list(QStringLiteral(":/custom/claude/tools.json"));
    QVERIFY(list.open(QIODevice::ReadOnly));
    QCOMPARE(protocol.loadTools(list.readAll()), QString());
    tools.init(protocol);
    const auto ask = [&protocol](const QString &tool, const QJsonObject &arguments) {
        const QJsonObject call{{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/call"}, {"params", QJsonObject{{"name", tool}, {"arguments", arguments}}}};
        const QJsonObject result = QJsonDocument::fromJson(protocol.handle(QJsonDocument(call).toJson(QJsonDocument::Compact))).object().value("result").toObject();
        return QJsonDocument::fromJson(result.value("content").toArray().first().toObject().value("text").toString().toUtf8()).object();
    };
    const QJsonObject byName{{"names", QJsonArray{"MPC_XY_CRUISE"}}};
    const QJsonObject bySearch{{"prefix", "MPC_"}};
    const QJsonObject change{{"reason", "a test"}, {"changes", QJsonArray{QJsonObject{{"name", "MPC_XY_CRUISE"}, {"value", 6}}}}};

    for (const bool current : {true, false}) {
        if (!current) {
            transfer->news(newsOf(State::Outdated, true, threeOf(), "it was lost"));
        }
        for (const QJsonObject &question : {byName, bySearch}) {
            const QJsonObject answer = ask("get_parameters", question);
            QCOMPARE(answer.value("parameters").toArray().count(), 1);
            QCOMPARE(answer.value("parameters_current").toBool(!current), current);
            QCOMPARE(answer.value("parameters_warning").toString().contains("it was lost"), !current);
        }
        const QJsonObject suggested = ask("suggest_parameters", change);
        QCOMPARE(suggested.value("waiting_for_the_user").toArray(), QJsonArray{"MPC_XY_CRUISE"});
        QCOMPARE(suggested.value("note").toString().contains("may be old"), !current);
    }
    QVERIFY(transfer->writes.empty());
}

/// The connection has to come to its end, and the user reads why there are no parameters
void ParameterTransferTest::_nothingCame()
{
    transfer->first = newsOf(State::Incomplete, false, List(), "it does not answer", 0);
    _connectMockLink(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    QVERIFY(_vehicle->isInitialConnectComplete());
    QVERIFY(!manager->parametersReady() && !manager->parametersCurrent());
    QVERIFY(manager->loadWarning().contains("could not be read") && manager->loadWarning().contains("it does not answer"));

    QSignalSpy ready(manager, &ParameterManager::parametersReadyChanged);
    transfer->news(newsOf(State::Complete, true, threeOf()));
    QCOMPARE(ready.count(), 1);
    QVERIFY(manager->parametersCurrent());
}

/// A whole list is much for the link of a vehicle that flies
void ParameterTransferTest::_askedAgainOnlyDisarmed()
{
    List part = threeOf();
    (void) part.remove("MPC_XY_CRUISE");
    transfer->first = newsOf(State::Incomplete, false, part, "some have not come");
    _connectMockLink(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    transfer->atOnce = false;
    _vehicle->setArmed(true, false);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->armed(), 10000);
    transfer->loads.clear();
    // Values that change all the time put nothing off
    for (int i = 0; i < 30; ++i) {
        News news = newsOf(State::Incomplete, false, {}, "some have not come");
        news.changed["SYS_AUTOSTART"] = whole(4001 + i);
        transfer->news(news);
        QTest::qWait(ParameterManager::kTestNoNewParameterTimeoutMs / 20);
    }
    QVERIFY(transfer->loads.empty());
    _vehicle->setArmed(false, false);
    QTRY_VERIFY_WITH_TIMEOUT(!_vehicle->armed(), 10000);
    QTRY_COMPARE_WITH_TIMEOUT(int(transfer->loads.size()), 1, 3 * ParameterManager::kTestNoNewParameterTimeoutMs);
}

/// Another program in the vehicle has other parameters. A page may still show the old one
void ParameterTransferTest::_goneAndBack()
{
    _connectMockLink(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    const QPointer<Fact> cruise = manager->getParameter(kAutopilot, "MPC_XY_CRUISE");
    List without = threeOf();
    (void) without.remove("MPC_XY_CRUISE");
    transfer->news(newsOf(State::Complete, true, without, {}, 2));
    QVERIFY(!manager->parameterExists(kAutopilot, "MPC_XY_CRUISE"));
    QVERIFY(cruise);
    QCOMPARE(cruise->rawValue().toFloat(), 5.f);

    List again = threeOf();
    again["MPC_XY_CRUISE"] = real(6.f);
    transfer->news(newsOf(State::Complete, true, again));
    QCOMPARE(manager->getParameter(kAutopilot, "MPC_XY_CRUISE"), cruise.data());
    QCOMPARE(cruise->rawValue().toFloat(), 6.f);
}

void ParameterTransferTest::_anotherType()
{
    _connectMockLink(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    const QPointer<Fact> old = manager->getParameter(kAutopilot, "MPC_XY_CRUISE");
    List list = threeOf();
    list["MPC_XY_CRUISE"] = whole(6);
    transfer->news(newsOf(State::Complete, true, list));
    Fact *const now = manager->getParameter(kAutopilot, "MPC_XY_CRUISE");
    QVERIFY(old && now != old);
    QCOMPARE(now->type(), FactMetaData::valueTypeInt32);
    QCOMPARE(now->rawValue(), QVariant(qint32(6)));
    old->forceSetRawValue(9.f);
    QVERIFY(transfer->writes.empty());
}

/// For a vehicle that flies when the app connects
void ParameterTransferTest::_onlyFromTheStore()
{
    transfer->first = newsOf(State::Incomplete, false, List(), "it does not answer", 0);
    _connectMockLink(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    QSignalSpy notInStore(manager, &ParameterManager::cacheCheckOnlyFailed);
    QSignalSpy failed(manager, &ParameterManager::initialParametersRequestFailed);
    manager->tryHashCheckCacheLoad();
    QVERIFY(transfer->loads.back() == ParameterTransfer::From::OnlyStore);
    QTRY_COMPARE(notInStore.count(), 1);
    QCOMPARE(failed.count(), 0);
    manager->setParameterDownloadSkipped(true);         // as InitialConnectStateMachine then does
    QCOMPARE(manager->loadWarning(), QString());
    transfer->loads.clear();
    QTest::qWait(3 * ParameterManager::kTestNoNewParameterTimeoutMs / 2);
    QVERIFY(transfer->loads.empty());                   // nobody asks for the whole list by itself

    transfer->first = newsOf(State::Complete, true, threeOf());
    manager->tryHashCheckCacheLoad();
    QTRY_VERIFY(manager->parametersReady());
    QVERIFY(manager->parametersCurrent() && !manager->parameterDownloadSkipped());
}

void ParameterTransferTest::_onlyTheAutopilot()
{
    _connectMockLink(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    transfer->loads.clear();
    expectLogMessage("FactSystem.ParameterManager", QtWarningMsg, QRegularExpression("only the parameters of the autopilot"));
    manager->refreshAllParameters(MAV_COMP_ID_UDP_BRIDGE);
    verifyExpectedLogMessage();
    QVERIFY(transfer->loads.empty());
    QSignalSpy failed(manager, &ParameterManager::_paramRequestReadFailure);
    manager->refreshParameter(MAV_COMP_ID_UDP_BRIDGE, "WIFI_CHANNEL");
    QCOMPARE(failed.count(), 0);                        // not before it has returned
    QTRY_COMPARE(failed.count(), 1);
    QVERIFY(transfer->reads.isEmpty());

    manager->refreshAllParameters();
    QVERIFY(transfer->loads.back() == ParameterTransfer::From::Vehicle);        // the user wants to know: not from the store
}

void ParameterTransferTest::_refusedWriteShowsWhatTheVehicleHas()
{
    _connectMockLink(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    Fact *const cruise = manager->getParameter(kAutopilot, "MPC_XY_CRUISE");
    QSignalSpy failed(manager, &ParameterManager::_paramSetFailure);
    QSignalSpy written(manager, &ParameterManager::_paramSetSuccess);

    cruise->setRawValue(9.f);
    QCOMPARE(int(transfer->writes.size()), 1);
    QCOMPARE(transfer->writes.back().name, QString("MPC_XY_CRUISE"));
    QCOMPARE(transfer->writes.back().value.type, int(MAV_PARAM_TYPE_REAL32));
    QCOMPARE(transfer->writes.back().value.value, QVariant(9.f));
    QVERIFY(manager->pendingWrites());
    expectLogMessage("API.QGCApplication.AppMessage", QtDebugMsg, QRegularExpression("MPC_XY_CRUISE was not written. because"));
    transfer->writes.back().reply(real(5.f), "because");
    verifyExpectedLogMessage();
    QVERIFY(!manager->pendingWrites());
    QCOMPARE(cruise->rawValue().toFloat(), 5.f);
    QCOMPARE(failed.count(), 1);
    QCOMPARE(written.count(), 0);
    QCOMPARE(int(transfer->writes.size()), 1);          // showing it is no edit

    cruise->setRawValue(8.f);
    transfer->writes.back().reply(real(8.f), QString());
    QCOMPARE(cruise->rawValue().toFloat(), 8.f);
    QCOMPARE(written.count(), 1);
}

void ParameterTransferTest::_laterEditIsNotUndone()
{
    _connectMockLink(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    Fact *const cruise = manager->getParameter(kAutopilot, "MPC_XY_CRUISE");
    cruise->setRawValue(8.f);
    cruise->setRawValue(9.f);
    QCOMPARE(int(transfer->writes.size()), 2);
    transfer->writes[0].reply(real(8.f), QString());
    QCOMPARE(cruise->rawValue().toFloat(), 9.f);
    QVERIFY(manager->pendingWrites());
    transfer->writes[1].reply(real(9.f), QString());
    QCOMPARE(cruise->rawValue().toFloat(), 9.f);
    QVERIFY(!manager->pendingWrites());
}

/// Whatever happens: the vehicle is not asked by ParameterManager, and what it says by itself is not taken from the message
void ParameterTransferTest::_nothingIsSent()
{
    int sent = 0;
    const auto connection = connect(MultiVehicleManager::instance(), &MultiVehicleManager::vehicleAdded, this, [&sent](Vehicle *vehicle) {
        const SharedLinkInterfacePtr link = vehicle->vehicleLinkManager()->primaryLink().lock();
        (void) QObject::connect(link.get(), &LinkInterface::bytesSent, vehicle, [&sent](LinkInterface *, const QByteArray &data) {
            sent += data.contains("MPC_XY_CRUISE") || data.contains("_HASH_CHECK");
        }, Qt::DirectConnection);
    });
    _connectMockLink(MAV_AUTOPILOT_PX4);
    (void) disconnect(connection);
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    transfer->atOnce = false;
    transfer->news(newsOf(State::Outdated, true, {}, "the engine has failed"));
    manager->refreshAllParameters();
    manager->refreshParameter(kAutopilot, "MPC_XY_CRUISE");
    manager->bulkRefresh(kAutopilot, {"MPC_*"});
    manager->getParameter(kAutopilot, "MPC_XY_CRUISE")->setRawValue(9.f);
    QTest::qWait(500);
    QCOMPARE(sent, 0);
    QCOMPARE(transfer->reads, QStringList({"MPC_XY_CRUISE", "MPC_XY_CRUISE"}));

    _mockLink->setInt32ParamValue(kAutopilot, "SYS_AUTOSTART", 6001);
    mavlink_message_t message{};
    const char name[MAVLINK_MSG_PARAM_REQUEST_READ_FIELD_PARAM_ID_LEN] = "SYS_AUTOSTART";       // all 16 are read
    (void) mavlink_msg_param_request_read_pack_chan(200, 1, _mockLink->mavlinkChannel(), &message, uint8_t(_vehicle->id()), kAutopilot, name, -1);
    (void) _vehicle->sendMessageOnLinkThreadSafe(_mockLink, message);
    QTest::qWait(500);
    QCOMPARE(manager->getParameter(kAutopilot, "SYS_AUTOSTART")->rawValue().toInt(), 4001);
}
