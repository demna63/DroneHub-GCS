#include "MAVLinkLib.h"

#include <asio/post.hpp>

#include "EngineParts.h"

#include "EngineParamsTest.h"

#include "EngineHost.h"
#include "EngineParamValue.h"
#include "EngineParams.h"
#include "Fact.h"
#include "FTPManager.h"
#include "LinkManager.h"
#include "MockConfiguration.h"
#include "MockLink.h"
#include "MultiVehicleManager.h"
#include "ParameterEditorController.h"
#include "ParameterManager.h"
#include "StagedParameters.h"
#include "Vehicle.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QRegularExpression>
#include <QtTest/QSignalSpy>
#include <QtTest/QTest>

#include <atomic>
#include <bit>
#include <limits>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>

UT_REGISTER_TEST(EngineParamsTest, TestLabel::Integration, TestLabel::Vehicle)

namespace {

constexpr int kWaitMsecs = 60000;
constexpr int kAutopilot = MAV_COMP_ID_AUTOPILOT1;
constexpr uint8_t kOtherStation = 200;

int paramMessagesIn(const char *data, qsizetype size)
{
    int count = 0;
    dh::Decoder().feed(std::span(reinterpret_cast<const uint8_t *>(data), size_t(size)), [&count](const mavlink_message_t &message) {
        count += message.sysid != kOtherStation
              && (message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_LIST || message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_READ || message.msgid == MAVLINK_MSG_ID_PARAM_SET);
    });
    return count;
}

/// Where MockLink is not as a vehicle is. The engine relies on what PX4 and ArduPilot do, ParameterManager does not
class LikeAVehicle
{
public:
    /// MockLink asserts that everybody is asked for the list. The engine asks only the autopilot
    QByteArray toMock(std::span<const uint8_t> data)
    {
        return _each(data, [this](mavlink_message_t &message) {
            if (message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_LIST) {
                mavlink_param_request_list_t request;
                mavlink_msg_param_request_list_decode(&message, &request);
                request.target_component = MAV_COMP_ID_ALL;
                mavlink_status_t status = _statusFor(message);
                (void) mavlink_msg_param_request_list_encode_status(message.sysid, message.compid, &status, &message, &request);
            } else if (message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_READ && mavlink_msg_param_request_read_get_param_index(&message) == -1) {
                char name[MAVLINK_MSG_PARAM_REQUEST_READ_FIELD_PARAM_ID_LEN + 1] = {};
                (void) mavlink_msg_param_request_read_get_param_id(&message, name);
                _asked.insert(name);
            } else if (message.msgid == MAVLINK_MSG_ID_COMMAND_LONG && mavlink_msg_command_long_get_command(&message) == MAV_CMD_REQUEST_MESSAGE
                       && mavlink_msg_command_long_get_param1(&message) == MAVLINK_MSG_ID_SYSTEM_TIME) {
                _timeAsked = true;
                _takeOut(message);
            } else if (message.msgid == MAVLINK_MSG_ID_PARAM_SET && message.sysid != kOtherStation) {
                ++sets;
                _answersToCome = true;
                if (halves) {
                    mavlink_param_set_t set;
                    mavlink_msg_param_set_decode(&message, &set);
                    set.param_value /= 2;
                    mavlink_status_t status = _statusFor(message);
                    (void) mavlink_msg_param_set_encode_status(message.sysid, message.compid, &status, &message, &set);
                }
            }
        });
    }
    /// The hash of PX4 comes with the number of the parameters, MockLink says 0. What was asked for by its name comes from
    /// ArduPilot without an index, from MockLink with one. And MockLink has no number of its hardware: then nobody can say after
    /// a break whether it is the same vehicle. Nor does it say when it has started
    QByteArray toEngine(const QByteArray &data)
    {
        return _each(std::span(reinterpret_cast<const uint8_t *>(data.constData()), size_t(data.size())), [this](mavlink_message_t &message) {
            if (message.msgid == MAVLINK_MSG_ID_AUTOPILOT_VERSION) {
                mavlink_autopilot_version_t version;
                mavlink_msg_autopilot_version_decode(&message, &version);
                version.uid = hardware;
                mavlink_status_t status = _statusFor(message);
                (void) mavlink_msg_autopilot_version_encode_status(message.sysid, message.compid, &status, &message, &version);
                return;
            }
            if (message.msgid == MAVLINK_MSG_ID_VIBRATION && _timeAsked.exchange(false)) {
                mavlink_system_time_t time{};
                time.time_boot_ms = uint32_t(_sinceStart.elapsed()) + 60000;
                mavlink_status_t status = _statusFor(message);
                (void) mavlink_msg_system_time_encode_status(message.sysid, kAutopilot, &status, &message, &time);
                return;
            }
            if (message.msgid != MAVLINK_MSG_ID_PARAM_VALUE || message.compid != kAutopilot) {
                return;
            }
            if (++_values > most || (_answersToCome.exchange(false) && lostAnswers > 0 && lostAnswers-- > 0)) {
                _takeOut(message);
                return;
            }
            mavlink_param_value_t value;
            mavlink_msg_param_value_decode(&message, &value);
            const std::string name(value.param_id, strnlen(value.param_id, sizeof(value.param_id)));
            const bool isStrange = strange && name == "SYS_AUTOSTART";
            if (isStrange) {
                value.param_type = MAV_PARAM_TYPE_INT64;
            }
            if (name == "_HASH_CHECK") {
                value.param_count = _count;
            } else {
                _count = value.param_count;
                if (_asked.erase(name) > 0) {
                    value.param_index = UINT16_MAX;
                } else if (!isStrange) {
                    return;
                }
            }
            mavlink_status_t status = _statusFor(message);
            (void) mavlink_msg_param_value_encode_status(message.sysid, message.compid, &status, &message, &value);
        });
    }

private:
    /// Then _each() leaves it out
    static void _takeOut(mavlink_message_t &message)
    {
        message.msgid = MAVLINK_MSG_ID_HEARTBEAT;
        message.len = 0;
    }
    /// With the same number: otherwise the engine counts it as lost
    static mavlink_status_t _statusFor(const mavlink_message_t &message)
    {
        mavlink_status_t status{};
        status.current_tx_seq = message.seq;
        return status;
    }
    template<typename Change> static QByteArray _each(std::span<const uint8_t> data, Change change)
    {
        QByteArray all;
        dh::Decoder().feed(data, [&all, &change](const mavlink_message_t &message) {
            mavlink_message_t to = message;
            change(to);
            if (to.len == 0) {
                return;
            }
            uint8_t buffer[MAVLINK_MAX_PACKET_LEN];
            (void) all.append(reinterpret_cast<const char *>(buffer), mavlink_msg_to_send_buffer(buffer, &to));
        });
        return all;
    }

    std::set<std::string> _asked;
    uint16_t _count = 0;
    int _values = 0;
    std::atomic<bool> _timeAsked = false;
    std::atomic<bool> _answersToCome = false;
    const QElapsedTimer _sinceStart = []() { QElapsedTimer timer; timer.start(); return timer; }();

public:
    std::atomic<int> sets = 0;              ///< PARAM_SET of the engine
    std::atomic<int> lostAnswers = 0;       ///< the vehicle takes the value, and its answer to so many of them does not arrive
    std::atomic<bool> halves = false;       ///< the vehicle takes half of the value (of a float) that it is sent
    std::atomic<bool> strange = false;      ///< SYS_AUTOSTART has a type that no parameter has
    std::atomic<uint64_t> hardware = 1;
    std::atomic<int> most = std::numeric_limits<int>::max();        ///< so many values get to the engine, then none
};

}  // namespace

/// Between the engine and a MockLink, which has a thread of its own, as the engine has. It counts who sends messages of the parameters
class ParamBridge
{
    struct Shared
    {
        std::mutex mutex;
        dh::Transport::Handler *handler = nullptr;
        asio::io_context *loop = nullptr;
        MockLink *mock = nullptr;
        LikeAVehicle translate;
        std::atomic<bool> broken = false;       ///< nothing gets through to the engine or from it. The app still hears the vehicle
        std::atomic<int> byEngine = 0;
        std::atomic<int> byAll = 0;
    };
    class Way final : public dh::Transport
    {
    public:
        explicit Way(std::shared_ptr<Shared> shared) : _shared(std::move(shared)) {}
        ~Way() override { _set(nullptr); }
        void open(Handler &handler) override
        {
            _set(&handler);
            handler.opened();
        }
        bool send(std::span<const uint8_t> data, Peer) override
        {
            const std::lock_guard lock(_shared->mutex);
            if (_shared->mock && !_shared->broken) {
                _shared->byEngine += paramMessagesIn(reinterpret_cast<const char *>(data.data()), qsizetype(data.size()));
                const QByteArray bytes = _shared->translate.toMock(data);
                _shared->mock->writeBytesThreadSafe(bytes.constData(), int(bytes.size()));
            }
            return true;
        }
        void close() override { _set(nullptr); }

    private:
        void _set(Handler *handler)
        {
            const std::lock_guard lock(_shared->mutex);
            _shared->handler = handler;
        }
        std::shared_ptr<Shared> _shared;
    };

public:
    ~ParamBridge() { detach(); }

    void addTo(EngineHost &host)
    {
        QVERIFY(host.post([shared = _shared](EngineParts &parts) {
            shared->loop = &parts.loop;
            (void) parts.engine.addLink(std::make_unique<Way>(shared));
        }));
    }
    void attach(MockLink *mock)
    {
        {
            const std::lock_guard lock(_shared->mutex);
            _shared->mock = mock;
        }
        _connections << QObject::connect(mock, &MockLink::bytesReceived, mock, [shared = _shared](LinkInterface *, const QByteArray &data) {
            const std::lock_guard lock(shared->mutex);
            if (!shared->handler || shared->broken) {
                return;
            }
            asio::post(*shared->loop, [shared, data = shared->translate.toEngine(data)]() {
                if (shared->handler) {
                    shared->handler->received(std::span(reinterpret_cast<const uint8_t *>(data.constData()), size_t(data.size())));
                }
            });
        }, Qt::DirectConnection);
        _connections << QObject::connect(mock, &MockLink::writeBytesQueuedSignal, mock, [shared = _shared](const QByteArray &data) {
            shared->byAll += paramMessagesIn(data.constData(), data.size());
        }, Qt::DirectConnection);
        _connections << QObject::connect(mock, &QObject::destroyed, mock, [shared = _shared]() {
            const std::lock_guard lock(shared->mutex);
            shared->mock = nullptr;
        }, Qt::DirectConnection);
    }
    void detach()
    {
        for (const QMetaObject::Connection &connection : std::as_const(_connections)) {
            (void) QObject::disconnect(connection);
        }
        _connections.clear();
        const std::lock_guard lock(_shared->mutex);
        _shared->mock = nullptr;
    }
    void isAnotherOne() { ++_shared->translate.hardware; }
    /// The list stays unread for as long as the engine asks for the rest
    void onlySoMany(int values) { _shared->translate.most = values; }
    void breaks(bool broken) { _shared->broken = broken; }
    LikeAVehicle &vehicle() { return _shared->translate; }
    int sets() const { return _shared->translate.sets; }
    int byEngine() const { return _shared->byEngine; }
    int byApp() const { return _shared->byAll - _shared->byEngine; }

private:
    std::shared_ptr<Shared> _shared = std::make_shared<Shared>();
    QList<QMetaObject::Connection> _connections;
};

namespace {

/// As MockLink::startPX4MockLink() and startAPMArduCopterMockLink(), but every one has the same number
MockLink *startMock(MAV_AUTOPILOT autopilot)
{
    MockConfiguration *const mock = new MockConfiguration(QStringLiteral("EngineParamsTest"));
    mock->setFirmwareType(autopilot);
    mock->setVehicleType(MAV_TYPE_QUADROTOR);
    mock->setIncrementVehicleId(false);
    mock->setDynamic(true);
    SharedLinkConfigurationPtr config = LinkManager::instance()->addConfiguration(mock);
    return LinkManager::instance()->createConnectedLink(config) ? qobject_cast<MockLink *>(config->link()) : nullptr;
}

/// As another station does it: the vehicle takes it and says the new value to everybody
void writeAsAnother(MockLink *mock, const char *name, int32_t value)
{
    mavlink_param_union_t bits{};
    bits.param_int32 = value;
    char id[MAVLINK_MSG_PARAM_SET_FIELD_PARAM_ID_LEN] = {};
    (void) strncpy(id, name, sizeof(id));
    mavlink_message_t message{};
    (void) mavlink_msg_param_set_pack(kOtherStation, 1, &message, uint8_t(mock->vehicleId()), kAutopilot, id, bits.param_float, MAV_PARAM_TYPE_INT32);
    uint8_t buffer[MAVLINK_MAX_PACKET_LEN];
    mock->writeBytesThreadSafe(reinterpret_cast<const char *>(buffer), mavlink_msg_to_send_buffer(buffer, &message));
}

/// Everything that a page shows of it. The value to the last bit
QMap<QString, QStringList> textOf(ParameterManager *manager)
{
    QMap<QString, QStringList> all;
    for (const QString &name : manager->parameterNames(kAutopilot)) {
        Fact *const fact = manager->getParameter(kAutopilot, name);
        const QVariant value = fact->rawValue();
        QString exact = value.toString();
        if (value.typeId() == QMetaType::Float) {
            exact = QString::number(std::bit_cast<uint32_t>(value.toFloat()), 16);
        }
        all[name] = {QString::number(int(fact->type())), value.typeName(), exact, fact->shortDescription(), fact->longDescription(), fact->rawUnits(),
                     fact->rawMin().toString(), fact->rawMax().toString(), fact->group(), fact->category(), QString::number(fact->decimalPlaces()),
                     fact->defaultValueAvailable() ? fact->rawDefaultValue().toString() : QStringLiteral("no default"), fact->enumStrings().join('|')};
    }
    return all;
}

}  // namespace

EngineParamsTest::EngineParamsTest(QObject *parent) : VehicleTestManualConnect(parent) {}
EngineParamsTest::~EngineParamsTest() = default;

void EngineParamsTest::init()
{
    VehicleTestManualConnect::init();
    ignoreLogMessage("ComponentInformation.CompInfoGeneral", QtWarningMsg, QRegularExpression("schema validation"));
    ignoreLogMessage("default", QtInfoMsg, QRegularExpression("."));
    ignoreLogMessage("API.QGCApplication.AppMessage", QtDebugMsg, QRegularExpression("showAppMessage"));
    _store = std::make_unique<QTemporaryDir>();
    QVERIFY(_store->isValid());
}

void EngineParamsTest::cleanup()
{
    if (_bridge) {
        _bridge->detach();
    }
    VehicleTestManualConnect::cleanup();
    _params.reset();
    _host.reset();
    _bridge.reset();
    _store.reset();
    QVERIFY(!ParameterTransfer::instance());
}

void EngineParamsTest::_startEngine()
{
    _host = std::make_unique<EngineHost>();
    QVERIFY(_host->start());
    _params = std::make_unique<EngineParams>(_host.get(), _store->filePath("params"));
    QCOMPARE(ParameterTransfer::instance(), static_cast<ParameterTransfer *>(_params.get()));
    _bridge = std::make_unique<ParamBridge>();
    _bridge->addTo(*_host);
}

void EngineParamsTest::_connect(MAV_AUTOPILOT autopilot, const std::function<void()> &before)
{
    if (!_bridge) {
        _bridge = std::make_unique<ParamBridge>();      // only counts
    }
    QSignalSpy vehicle(MultiVehicleManager::instance(), &MultiVehicleManager::activeVehicleChanged);
    _mockLink = startMock(autopilot);
    QVERIFY(_mockLink);
    (void) connect(_mockLink, &QObject::destroyed, this, [this]() { _mockLink = nullptr; });
    _bridge->attach(_mockLink);
    QTRY_VERIFY_WITH_TIMEOUT(!vehicle.isEmpty(), kWaitMsecs);
    _vehicle = MultiVehicleManager::instance()->activeVehicle();
    QVERIFY(_vehicle);
    if (before) {
        before();
    }
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->isInitialConnectComplete(), 2 * kWaitMsecs);
}

void EngineParamsTest::_valuesAsTheAppHasThem_data()
{
    QTest::addColumn<int>("type");
    QTest::addColumn<qint64>("number");
    QTest::addColumn<QVariant>("expected");
    QTest::newRow("uint8") << int(MAV_PARAM_TYPE_UINT8) << qint64(255) << QVariant(quint32(255));
    QTest::newRow("int8") << int(MAV_PARAM_TYPE_INT8) << qint64(-128) << QVariant(qint32(-128));
    QTest::newRow("uint16") << int(MAV_PARAM_TYPE_UINT16) << qint64(65535) << QVariant(quint32(65535));
    QTest::newRow("int16") << int(MAV_PARAM_TYPE_INT16) << qint64(-32768) << QVariant(qint32(-32768));
    QTest::newRow("uint32") << int(MAV_PARAM_TYPE_UINT32) << qint64(4294967295) << QVariant(quint32(4294967295u));
    QTest::newRow("int32, lowest") << int(MAV_PARAM_TYPE_INT32) << qint64(std::numeric_limits<qint32>::min()) << QVariant(std::numeric_limits<qint32>::min());
    QTest::newRow("int32, no float has it") << int(MAV_PARAM_TYPE_INT32) << qint64(16777217) << QVariant(qint32(16777217));
}

void EngineParamsTest::_valuesAsTheAppHasThem()
{
    QFETCH(const int, type);
    QFETCH(const qint64, number);
    QFETCH(const QVariant, expected);
    const auto value = paramForApp(uint8_t(type), dh::ParamValue{int64_t(number)});
    QVERIFY(value);
    QCOMPARE(value->type, type);
    QCOMPARE(value->value.typeId(), expected.typeId());     // a Fact takes one of another kind for another value
    QCOMPARE(value->value, expected);

    for (const float real : {0.1f, -0.f, std::numeric_limits<float>::denorm_min(), std::numeric_limits<float>::max(), std::numeric_limits<float>::quiet_NaN()}) {
        const auto same = paramForApp(MAV_PARAM_TYPE_REAL32, dh::ParamValue{real});
        QVERIFY(same);
        QCOMPARE(same->value.typeId(), int(QMetaType::Float));
        QCOMPARE(std::bit_cast<uint32_t>(same->value.toFloat()), std::bit_cast<uint32_t>(real));
    }
    QVERIFY(!paramForApp(MAV_PARAM_TYPE_INT64, dh::ParamValue{int64_t(number)}));
    QVERIFY(!paramForApp(uint8_t(type), dh::ParamValue{1.f}));
}

/// Otherwise the user reads the English text of the engine
void EngineParamsTest::_everyReasonHasAText()
{
    using Reason = dh::Params::Reason;
    for (int reason = int(Reason::NoVehicle); reason <= int(Reason::OtherValue); ++reason) {
        QVERIFY2(!EngineParams::causeText(reason).isEmpty(), qPrintable(QString::number(reason)));
    }
    QVERIFY(EngineParams::causeText(int(Reason::None)).isEmpty());
}

void EngineParamsTest::_offKeepsTheOldWay()
{
    QVERIFY(!ParameterTransfer::instance());
    _connect(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    QVERIFY(_vehicle->parameterManager()->parametersReady());
    QVERIFY(_vehicle->parameterManager()->parametersCurrent());
    QVERIFY(_bridge->byApp() > 0);
}

void EngineParamsTest::_readsTheSameAsTheOldWay_data()
{
    QTest::addColumn<int>("autopilot");
    QTest::newRow("PX4") << int(MAV_AUTOPILOT_PX4);
    QTest::newRow("ArduPilot") << int(MAV_AUTOPILOT_ARDUPILOTMEGA);
}

/// Names, types, values, descriptions, units, limits and default values: once by ParameterManager itself, once by the engine
void EngineParamsTest::_readsTheSameAsTheOldWay()
{
    QFETCH(const int, autopilot);
    _connect(MAV_AUTOPILOT(autopilot));
    QVERIFY(!QTest::currentTestFailed());
    QVERIFY(_vehicle->parameterManager()->parametersReady());
    const QMap<QString, QStringList> old = textOf(_vehicle->parameterManager());
    QVERIFY(old.count() > 100);
    _bridge->detach();
    _disconnectMockLink();
    _bridge.reset();

    _startEngine();
    int ready = 0;
    _connect(MAV_AUTOPILOT(autopilot), [this, &ready]() {
        (void) connect(_vehicle->parameterManager(), &ParameterManager::parametersReadyChanged, _vehicle, [&ready]() { ++ready; });
    });
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    QVERIFY(manager->parametersReady());
    QVERIFY2(manager->parametersCurrent(), qPrintable(manager->loadWarning()));
    QVERIFY(!manager->missingParameters());
    QCOMPARE(ready, 1);
    if (autopilot == MAV_AUTOPILOT_ARDUPILOTMEGA) {
        // They come in a file, after the list
        const QString one = QStringLiteral("INS_ACCOFFS_X");
        QVERIFY(old.contains(one));
        QTRY_VERIFY_WITH_TIMEOUT(textOf(manager).value(one) == old.value(one), kWaitMsecs);
    }
    const QMap<QString, QStringList> now = textOf(manager);
    QCOMPARE(now.keys(), old.keys());
    for (auto it = old.cbegin(); it != old.cend(); ++it) {
        QCOMPARE(now.value(it.key()), it.value());
    }
    QVERIFY(_bridge->byEngine() > 0);
    QCOMPARE(_bridge->byApp(), 0);
}

void EngineParamsTest::_whatOthersChangeIsShown()
{
    _startEngine();
    _connect(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    QVERIFY2(manager->parametersCurrent(), qPrintable(manager->loadWarning()));
    Fact *const fact = manager->getParameter(kAutopilot, "SYS_AUTOSTART");
    const int before = _bridge->byEngine();
    writeAsAnother(_mockLink, "SYS_AUTOSTART", 16777217);
    QTRY_COMPARE_WITH_TIMEOUT(fact->rawValue(), QVariant(qint32(16777217)), 10000);
    QTest::qWait(300);
    QCOMPARE(_bridge->byApp(), 0);                      // it is not sent back
    QCOMPARE(_bridge->byEngine(), before);
}

/// Meanwhile somebody changes a parameter. What the app shows is said to be old, until it is the new one
void EngineParamsTest::_lostIsOldAndThenNew()
{
    _startEngine();
    _connect(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    QVERIFY2(manager->parametersCurrent(), qPrintable(manager->loadWarning()));
    Fact *const fact = manager->getParameter(kAutopilot, "SYS_AUTOSTART");
    const int old = fact->rawValue().toInt();
    QStringList wrong;
    const auto look = connect(manager, &ParameterManager::parametersCurrentChanged, this, [manager, fact, &wrong]() {
        if (manager->parametersCurrent() && fact->rawValue().toInt() != 4711) {
            wrong << fact->rawValue().toString();
        }
    });

    _bridge->breaks(true);
    QTRY_VERIFY_WITH_TIMEOUT(!manager->parametersCurrent(), kWaitMsecs);
    QVERIFY(manager->parametersReady());
    QVERIFY(manager->loadWarning().contains("may be old"));
    _mockLink->setInt32ParamValue(kAutopilot, "SYS_AUTOSTART", 4711);
    QCOMPARE(fact->rawValue().toInt(), old);
    _bridge->breaks(false);
    QTRY_VERIFY_WITH_TIMEOUT(manager->parametersCurrent(), 2 * kWaitMsecs);
    QCOMPARE(fact->rawValue().toInt(), 4711);
    QCOMPARE(manager->loadWarning(), QString());
    QCOMPARE(wrong, QStringList());
    QCOMPARE(_bridge->byApp(), 0);
    (void) disconnect(look);
}

void EngineParamsTest::_oneByItsName()
{
    _startEngine();
    _connect(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    QVERIFY2(manager->parametersCurrent(), qPrintable(manager->loadWarning()));
    QSignalSpy read(manager, &ParameterManager::_paramRequestReadSuccess);
    QSignalSpy failed(manager, &ParameterManager::_paramRequestReadFailure);

    _mockLink->setInt32ParamValue(kAutopilot, "SYS_AUTOSTART", 4711);      // and the vehicle says nothing
    manager->refreshParameter(kAutopilot, "SYS_AUTOSTART");
    QTRY_COMPARE_WITH_TIMEOUT(read.count(), 1, 10000);
    QCOMPARE(manager->getParameter(kAutopilot, "SYS_AUTOSTART")->rawValue().toInt(), 4711);

    read.clear();
    const int many = int(manager->parameterNames(kAutopilot).filter(QRegularExpression("^MPC_")).count());
    QVERIFY(many > 10);
    manager->bulkRefresh(kAutopilot, {"MPC_*"});
    QTRY_COMPARE_WITH_TIMEOUT(read.count(), many, kWaitMsecs);
    QCOMPARE(failed.count(), 0);

    _mockLink->setParamRequestReadFailureMode(MockLink::FailParamRequestReadNoResponse);
    manager->refreshParameter(kAutopilot, "SYS_AUTOSTART");
    QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, kWaitMsecs);
    QCOMPARE(_bridge->byApp(), 0);
}

void EngineParamsTest::_connectWithEngine(MAV_AUTOPILOT autopilot)
{
    _startEngine();
    _connect(autopilot);
    QVERIFY(!QTest::currentTestFailed());
    QTRY_VERIFY2_WITH_TIMEOUT(_vehicle->parameterManager()->parametersCurrent(), qPrintable(_vehicle->parameterManager()->loadWarning()), kWaitMsecs);
}

/// It is not left out in silence: the user reads that the list is not whole
void EngineParamsTest::_unknownTypeIsSaid()
{
    _startEngine();
    _bridge->vehicle().strange = true;
    bool wasRight = false;
    _connect(MAV_AUTOPILOT_PX4, [this, &wasRight]() {
        ParameterManager *const manager = _vehicle->parameterManager();
        (void) connect(manager, &ParameterManager::parametersCurrentChanged, _vehicle, [manager, &wasRight]() { wasRight |= manager->parametersCurrent(); });
    });
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    QTRY_VERIFY2_WITH_TIMEOUT(manager->loadWarning().contains("type"), qPrintable(manager->loadWarning()), kWaitMsecs);
    QVERIFY(!manager->parametersCurrent());
    QVERIFY(!wasRight);
}

void EngineParamsTest::_writes_data()
{
    QTest::addColumn<int>("autopilot");
    QTest::addColumn<QString>("real");
    QTest::addColumn<QString>("whole");
    QTest::newRow("PX4") << int(MAV_AUTOPILOT_PX4) << "MC_ROLLRATE_P" << "SYS_AUTOSTART";
    QTest::newRow("ArduPilot") << int(MAV_AUTOPILOT_ARDUPILOTMEGA) << "ATC_RAT_RLL_P" << "LOG_BITMASK";
}

void EngineParamsTest::_writes()
{
    QFETCH(const int, autopilot);
    QFETCH(const QString, real);
    QFETCH(const QString, whole);
    _connectWithEngine(MAV_AUTOPILOT(autopilot));
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    StagedParameters staged;
    staged.init();
    const QVariantList names{real, whole};
    for (const QVariant &name : names) {
        QVERIFY2(manager->parameterExists(kAutopilot, name.toString()), qPrintable(name.toString()));
        Fact *const fact = manager->getParameter(kAutopilot, name.toString());
        QCOMPARE(staged.setRaw(fact, name == real ? fact->rawValue().toFloat() * 1.1f : fact->rawValue().toFloat() + 1), QString());
    }
    QCOMPARE(staged.count(), 2);
    const QVariant first = staged.rawValue(manager->getParameter(kAutopilot, real));
    const QVariant second = staged.rawValue(manager->getParameter(kAutopilot, whole));
    staged.write();
    QVERIFY(manager->pendingWrites());
    QTRY_VERIFY_WITH_TIMEOUT(!staged.writing(), 10000);
    QVERIFY2(!staged.failed(), qPrintable(staged.message()));
    QCOMPARE(staged.count(), 0);
    QVERIFY(!manager->pendingWrites());
    QCOMPARE(_mockLink->paramValue(kAutopilot, real).toFloat(), first.toFloat());
    // An ArduPilot gets the number of an integer as a float. MockLink keeps the bits of it
    QCOMPARE(_mockLink->paramValue(kAutopilot, whole).toInt(), autopilot == MAV_AUTOPILOT_PX4 ? second.toInt() : std::bit_cast<int>(second.toFloat()));
    QCOMPARE(manager->getParameter(kAutopilot, whole)->rawValue().toInt(), second.toInt());
    QCOMPARE(manager->getParameter(kAutopilot, real)->rawValue().toFloat(), first.toFloat());
    QCOMPARE(_bridge->sets(), 2);
    QCOMPARE(_bridge->byApp(), 0);
    QVERIFY(manager->parametersCurrent());
}

void EngineParamsTest::_failedWriteSaysWhy_data()
{
    QTest::addColumn<QString>("what");
    QTest::addColumn<QString>("why");           ///< empty: written
    QTest::addColumn<double>("factor");         ///< what the vehicle has at the end, by what it had
    QTest::newRow("the answer is lost") << "lost" << "" << 1.2;
    QTest::newRow("refused") << "refused" << "outside the limits of the vehicle" << 1.;
    QTest::newRow("not taken") << "kept" << "has kept the old value" << 1.;
    QTest::newRow("another value") << "other" << "has set another value" << 0.6;
    QTest::newRow("nothing is heard") << "silent" << "may have the old value or the new one" << 1.;
}

/// StagedParameters waits 15 s for one change: the engine has to end before
void EngineParamsTest::_failedWriteSaysWhy()
{
    QFETCH(const QString, what);
    QFETCH(const QString, why);
    QFETCH(const double, factor);
    _connectWithEngine(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    Fact *const gain = manager->getParameter(kAutopilot, "MC_ROLLRATE_P");
    const float old = gain->rawValue().toFloat();
    StagedParameters staged;
    staged.init();
    QCOMPARE(staged.setRaw(gain, old * 1.2f), QString());
    if (what == "lost") {
        _bridge->vehicle().lostAnswers = 1;
    } else if (what == "refused") {
        _mockLink->setParamSetFailureMode(MockLink::FailParamSetParamError);
    } else if (what == "other") {
        _bridge->vehicle().halves = true;
    } else {
        _mockLink->setParamSetFailureMode(MockLink::FailParamSetNoAck);
        if (what == "silent") {
            _mockLink->setParamRequestReadFailureMode(MockLink::FailParamRequestReadNoResponse);
        }
    }
    QElapsedTimer time;
    time.start();
    staged.write();
    QTRY_VERIFY_WITH_TIMEOUT(!staged.writing(), 20000);
    qInfo() << "ended after ms" << time.elapsed();
    QVERIFY2(time.elapsed() < 14000, qPrintable(QString::number(time.elapsed())));
    QCOMPARE(staged.failed(), !why.isEmpty());
    QVERIFY2(staged.message().contains(why), qPrintable(staged.message()));
    QVERIFY(!manager->pendingWrites());
    QCOMPARE(gain->rawValue().toFloat(), what == "other" ? old * 1.2f / 2 : float(old * factor));
    QCOMPARE(_mockLink->paramValue(kAutopilot, "MC_ROLLRATE_P").toFloat(), gain->rawValue().toFloat());
    QCOMPARE(staged.count(), why.isEmpty() ? 0 : 1);
    QCOMPARE(_bridge->byApp(), 0);
    if (what == "silent") {
        // The engine asks for this one a few times more. Then nobody knows what the vehicle has, and the app says so
        QTRY_VERIFY_WITH_TIMEOUT(!manager->parametersCurrent(), 20000);
    }
}

/// The rest is not sent, and the one that is on its way is not sent again
void EngineParamsTest::_armedInTheMiddle()
{
    _connectWithEngine(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    StagedParameters staged;
    staged.init();
    Fact *const gain = manager->getParameter(kAutopilot, "MC_ROLLRATE_P");
    Fact *const next = manager->getParameter(kAutopilot, "MC_PITCHRATE_P");
    const float old = gain->rawValue().toFloat();
    const float oldNext = next->rawValue().toFloat();
    QCOMPARE(staged.setRaw(gain, old * 1.2f), QString());
    QCOMPARE(staged.setRaw(next, oldNext * 1.2f), QString());
    _mockLink->setParamSetFailureMode(MockLink::FailParamSetNoAck);
    (void) connect(_mockLink, &MockLink::writeBytesQueuedSignal, this, [this](const QByteArray &data) {
        if (paramMessagesIn(data.constData(), data.size()) > 0) {
            _mockLink->setArmed(true);
        }
    }, Qt::DirectConnection);
    staged.write();
    QTRY_VERIFY_WITH_TIMEOUT(!staged.writing(), 20000);
    QVERIFY(staged.failed());
    QCOMPARE(staged.count(), 2);
    QCOMPARE(_bridge->sets(), 1);
    QCOMPARE(gain->rawValue().toFloat(), old);
    QCOMPARE(_mockLink->paramValue(kAutopilot, "MC_PITCHRATE_P").toFloat(), oldNext);
    _mockLink->setArmed(false);
}

void EngineParamsTest::_gainInFlightAfterABreak_data()
{
    QTest::addColumn<QString>("what");
    QTest::addColumn<QString>("why");
    QTest::newRow("the same value") << "same" << "";
    QTest::newRow("somebody has changed it") << "changed" << "another value than the one that was shown";
    QTest::newRow("refused") << "refused" << "outside the limits of the vehicle";
    QTest::newRow("a large step") << "large" << "too large a step";
}

/// The user's decision: the list is not read in flight. This one parameter is, then it is written, and the warning stays
void EngineParamsTest::_gainInFlightAfterABreak()
{
    QFETCH(const QString, what);
    QFETCH(const QString, why);
    _connectWithEngine(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    Fact *const gain = manager->getParameter(kAutopilot, "MC_ROLLRATE_P");
    const float old = gain->rawValue().toFloat();
    _mockLink->setArmed(true);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->armed(), 10000);
    _bridge->breaks(true);
    QTRY_VERIFY_WITH_TIMEOUT(!manager->parametersCurrent(), kWaitMsecs);
    if (what == "changed") {
        _mockLink->setMockParamValue(kAutopilot, "MC_ROLLRATE_P", old * 1.5f);
    } else if (what == "refused") {
        _mockLink->setParamSetFailureMode(MockLink::FailParamSetParamError);
    }
    _bridge->breaks(false);
    QTest::qWait(5000);         // the engine hears it again, and does not read the list
    QVERIFY(!manager->parametersCurrent());
    const QString warning = manager->loadWarning();
    QVERIFY(!warning.isEmpty());

    StagedParameters staged;
    staged.init();
    QCOMPARE(staged.setRaw(gain, old * (what == "large" ? 3.f : 1.2f)), QString());
    QElapsedTimer time;
    time.start();
    staged.writeInFlight();
    if (what == "large") {
        QVERIFY(!staged.writing());
        QVERIFY(staged.flightObstacle().contains(why));
        QCOMPARE(_bridge->sets(), 0);
        _mockLink->setArmed(false);
        return;
    }
    QTRY_VERIFY_WITH_TIMEOUT(!staged.writing(), 20000);
    qInfo() << "ended after ms" << time.elapsed();
    QCOMPARE(staged.failed(), !why.isEmpty());
    QVERIFY2(staged.message().contains(why), qPrintable(staged.message()));
    QCOMPARE(_bridge->sets(), what == "changed" ? 0 : 1);
    const float now = what == "same" ? old * 1.2f : what == "changed" ? old * 1.5f : old;
    QCOMPARE(gain->rawValue().toFloat(), now);
    QCOMPARE(_mockLink->paramValue(kAutopilot, "MC_ROLLRATE_P").toFloat(), now);
    QVERIFY(!manager->parametersCurrent());
    QCOMPARE(manager->loadWarning(), warning);
    if (what == "same") {       // and once more: the app knows this value from the write
        QCOMPARE(staged.setRaw(gain, old * 1.3f), QString());
        staged.writeInFlight();
        QTRY_VERIFY_WITH_TIMEOUT(!staged.writing(), 20000);
        QVERIFY2(!staged.failed(), qPrintable(staged.message()));
        QCOMPARE(_mockLink->paramValue(kAutopilot, "MC_ROLLRATE_P").toFloat(), old * 1.3f);
    }
    QCOMPARE(_bridge->byApp(), 0);
    _mockLink->setArmed(false);
}

/// As a calibration does it. The same one twice too: the later value stays
void EngineParamsTest::_manyWritesInARow()
{
    _connectWithEngine(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    QSignalSpy written(manager, &ParameterManager::_paramSetSuccess);
    QSignalSpy failed(manager, &ParameterManager::_paramSetFailure);
    QMap<QString, float> values;
    for (const QString &name : manager->parameterNames(kAutopilot).filter(QRegularExpression("^(MC|FW)_"))) {
        Fact *const fact = manager->getParameter(kAutopilot, name);
        if (fact->type() == FactMetaData::valueTypeFloat && fact->rawValue().toFloat() != 0) {
            values[name] = fact->rawValue().toFloat() * 1.01f;
            fact->setRawValue(values[name]);
        }
    }
    QVERIFY(values.count() > 30);
    Fact *const twice = manager->getParameter(kAutopilot, "MC_ROLLRATE_P");
    values["MC_ROLLRATE_P"] = twice->rawValue().toFloat() * 1.02f;
    twice->setRawValue(values["MC_ROLLRATE_P"]);
    QVERIFY(manager->pendingWrites());
    QTRY_VERIFY_WITH_TIMEOUT(!manager->pendingWrites(), kWaitMsecs);
    QCOMPARE(failed.count(), 0);
    QCOMPARE(written.count(), values.count() + 1);
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
        QCOMPARE(_mockLink->paramValue(kAutopilot, it.key()).toFloat(), it.value());
        QCOMPARE(manager->getParameter(kAutopilot, it.key())->rawValue().toFloat(), it.value());
    }
    QCOMPARE(_bridge->byApp(), 0);
}

/// What is not in the vehicle is named with the reason, and the others are written
void EngineParamsTest::_fileIsWritten()
{
    _connectWithEngine(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    const float gain = manager->getParameter(kAutopilot, "MC_ROLLRATE_P")->rawValue().toFloat() * 1.1f;
    const int start = manager->getParameter(kAutopilot, "SYS_AUTOSTART")->rawValue().toInt() + 1;
    QFile file(_store->filePath("some.params"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    const auto line = [&](const char *name, const QString &value, int type) {
        (void) file.write(QStringLiteral("%1\t1\t%2\t%3\t%4\n").arg(_vehicle->id()).arg(name).arg(value).arg(type).toUtf8());
    };
    line("MC_ROLLRATE_P", QString::number(double(gain), 'g', 9), MAV_PARAM_TYPE_REAL32);
    line("NOT_IN_VEHICLE", "7", MAV_PARAM_TYPE_INT32);
    line("SYS_AUTOSTART", QString::number(start), MAV_PARAM_TYPE_INT32);
    file.close();

    QSignalSpy written(manager, &ParameterManager::_paramSetSuccess);
    QSignalSpy failed(manager, &ParameterManager::_paramSetFailure);
    ParameterEditorController controller;
    QVERIFY(controller.buildDiffFromFile(file.fileName()));
    expectLogMessage("API.QGCApplication.AppMessage", QtDebugMsg, QRegularExpression("NOT_IN_VEHICLE was not written.*Nothing was sent"));
    controller.sendDiff();
    QTRY_VERIFY_WITH_TIMEOUT(!manager->pendingWrites(), kWaitMsecs);
    verifyExpectedLogMessage();
    QCOMPARE(written.count(), 2);
    QCOMPARE(failed.count(), 1);
    QCOMPARE(_bridge->sets(), 2);
    QCOMPARE(_mockLink->paramValue(kAutopilot, "MC_ROLLRATE_P").toFloat(), gain);
    QCOMPARE(_mockLink->paramValue(kAutopilot, "SYS_AUTOSTART").toInt(), start);
    QCOMPARE(_bridge->byApp(), 0);
}

void EngineParamsTest::_fileIsNotWrittenToAnArmedVehicle_data()
{
    QTest::addColumn<bool>("before");
    QTest::newRow("it is armed already") << true;
    QTest::newRow("it is armed while the file is written") << false;
}

/// A file was prepared on the ground. It takes the engine many seconds, one parameter at a time, and the vehicle may take off meanwhile:
/// nothing more is sent then, the screen shows what the vehicle has, and the user reads one message, not one for every parameter
void EngineParamsTest::_fileIsNotWrittenToAnArmedVehicle()
{
    QFETCH(const bool, before);
    _connectWithEngine(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    QMap<QString, float> old;
    QFile file(_store->filePath("many.params"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    for (const QString &name : manager->parameterNames(kAutopilot).filter(QRegularExpression("^(MC|FW)_"))) {
        Fact *const fact = manager->getParameter(kAutopilot, name);
        if (fact->type() == FactMetaData::valueTypeFloat && fact->rawValue().toFloat() != 0) {
            old[name] = fact->rawValue().toFloat();
            (void) file.write(QStringLiteral("%1\t1\t%2\t%3\t%4\n").arg(_vehicle->id()).arg(name)
                              .arg(QString::number(double(old[name] * 1.01f), 'g', 9)).arg(int(MAV_PARAM_TYPE_REAL32)).toUtf8());
        }
    }
    file.close();
    QVERIFY(old.count() > 30);

    if (before) {
        _mockLink->setArmed(true);
        QTRY_VERIFY_WITH_TIMEOUT(_vehicle->armed(), 10000);
        QTest::qWait(1500);                     // the engine has heard it too
    } else {
        _mockLink->setParamSetFailureMode(MockLink::FailParamSetNoAck);     // the first one stays on its way
        (void) connect(_mockLink, &MockLink::writeBytesQueuedSignal, this, [this](const QByteArray &data) {
            if (paramMessagesIn(data.constData(), data.size()) > 0) {
                _mockLink->setArmed(true);
            }
        }, Qt::DirectConnection);
    }
    QSignalSpy written(manager, &ParameterManager::_paramSetSuccess);
    QSignalSpy failed(manager, &ParameterManager::_paramSetFailure);
    ParameterEditorController controller;
    QVERIFY(controller.buildDiffFromFile(file.fileName()));
    expectLogMessage("API.QGCApplication.AppMessage", QtDebugMsg,
                     QRegularExpression(QStringLiteral("\\b%1 parameters were not written\\. .*armed").arg(before ? old.count() : old.count() - 1)));
    controller.sendDiff();
    QTRY_VERIFY_WITH_TIMEOUT(!manager->pendingWrites(), 60000);
    verifyExpectedLogMessage();
    QCOMPARE(written.count(), 0);
    QCOMPARE(failed.count(), old.count());
    QCOMPARE(_bridge->sets(), before ? 0 : 1);
    for (auto it = old.cbegin(); it != old.cend(); ++it) {
        QCOMPARE(_mockLink->paramValue(kAutopilot, it.key()).toFloat(), it.value());
        QCOMPARE(manager->getParameter(kAutopilot, it.key())->rawValue().toFloat(), it.value());
    }
    QCOMPARE(_bridge->byApp(), 0);
    _mockLink->setArmed(false);
}

/// Behind a file the changes of the user would wait in the queue of the engine, and "the vehicle did not confirm" would be said of
/// one that was not sent yet and is written later all the same
void EngineParamsTest::_changesWaitForAFileThatIsBeingWritten()
{
    _connectWithEngine(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    int inFile = 0;
    QFile file(_store->filePath("long.params"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    for (const QString &name : manager->parameterNames(kAutopilot).filter(QRegularExpression("^(FW|EKF2|COM)_"))) {
        Fact *const fact = manager->getParameter(kAutopilot, name);
        if (fact->type() == FactMetaData::valueTypeFloat && fact->rawValue().toFloat() != 0) {
            (void) file.write(QStringLiteral("%1\t1\t%2\t%3\t%4\n").arg(_vehicle->id()).arg(name)
                              .arg(QString::number(double(fact->rawValue().toFloat() * 1.01f), 'g', 9)).arg(int(MAV_PARAM_TYPE_REAL32)).toUtf8());
            ++inFile;
        }
    }
    file.close();
    QVERIFY(inFile > 30);

    StagedParameters staged;
    staged.init();
    Fact *const gain = manager->getParameter(kAutopilot, "MC_ROLLRATE_P");
    const float old = gain->rawValue().toFloat();
    QCOMPARE(staged.setRaw(gain, old * 1.2f), QString());
    QSignalSpy failed(manager, &ParameterManager::_paramSetFailure);
    ParameterEditorController controller;
    QVERIFY(controller.buildDiffFromFile(file.fileName()));
    controller.sendDiff();
    QVERIFY(manager->pendingWrites());
    staged.write();
    QVERIFY(!staged.writing());
    QVERIFY(!staged.failed());
    QVERIFY2(staged.message().contains("still being written"), qPrintable(staged.message()));
    QCOMPARE(staged.count(), 1);                // it is still there, to be written afterwards
    QTRY_VERIFY_WITH_TIMEOUT(!manager->pendingWrites(), 120000);
    QCOMPARE(failed.count(), 0);
    QCOMPARE(_mockLink->paramValue(kAutopilot, "MC_ROLLRATE_P").toFloat(), old);
    staged.write();
    QTRY_VERIFY_WITH_TIMEOUT(!staged.writing(), 20000);
    QVERIFY2(!staged.failed(), qPrintable(staged.message()));
    QCOMPARE(_mockLink->paramValue(kAutopilot, "MC_ROLLRATE_P").toFloat(), old * 1.2f);
    QCOMPARE(_bridge->byApp(), 0);
}

/// Every write ends with a reason, and the screen does not keep what nobody has confirmed
void EngineParamsTest::_engineFailsWhileItWrites()
{
    expectLogMessage("DroneHub.EngineHost", QtCriticalMsg, QRegularExpression("has failed and stays off: broken on purpose"));
    _connectWithEngine(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    Fact *const gain = manager->getParameter(kAutopilot, "MC_ROLLRATE_P");
    const float old = gain->rawValue().toFloat();
    _mockLink->setParamSetFailureMode(MockLink::FailParamSetNoAck);
    StagedParameters staged;
    staged.init();
    QCOMPARE(staged.setRaw(gain, old * 1.2f), QString());
    staged.write();
    QTRY_COMPARE_WITH_TIMEOUT(_bridge->sets(), 1, 5000);
    QVERIFY(_host->post([](EngineParts &) { throw std::runtime_error("broken on purpose"); }));
    QTRY_VERIFY_WITH_TIMEOUT(!staged.writing(), 5000);
    verifyExpectedLogMessage();
    QVERIFY(staged.failed());
    QVERIFY2(staged.message().contains("broken on purpose") && staged.message().contains("old value or the new one"), qPrintable(staged.message()));
    QCOMPARE(gain->rawValue().toFloat(), old);

    staged.write();             // the next one is refused at once
    QTRY_VERIFY_WITH_TIMEOUT(!staged.writing(), 5000);
    QVERIFY2(staged.message().contains("Nothing was sent"), qPrintable(staged.message()));
    QCOMPARE(gain->rawValue().toFloat(), old);
    QCOMPARE(_bridge->byApp(), 0);
}

void EngineParamsTest::_vehicleGoesWhileItIsWritten()
{
    _connectWithEngine(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    _mockLink->setParamSetFailureMode(MockLink::FailParamSetNoAck);
    Fact *const gain = _vehicle->parameterManager()->getParameter(kAutopilot, "MC_ROLLRATE_P");
    StagedParameters staged;
    staged.init();
    QCOMPARE(staged.setRaw(gain, gain->rawValue().toFloat() * 1.2f), QString());
    staged.write();
    QTRY_COMPARE_WITH_TIMEOUT(_bridge->sets(), 1, 5000);
    _bridge->detach();
    _disconnectMockLink();
    QTest::qWait(1000);         // the engine still tries
    QVERIFY(!MultiVehicleManager::instance()->activeVehicle());
    QVERIFY(!staged.writing());
}

/// Nobody goes back to the old way, and every request ends
void EngineParamsTest::_engineGoesBeforeTheVehicle()
{
    _connectWithEngine(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    Fact *const gain = manager->getParameter(kAutopilot, "MC_ROLLRATE_P");
    const float old = gain->rawValue().toFloat();
    QSignalSpy notRead(manager, &ParameterManager::_paramRequestReadFailure);
    QSignalSpy notWritten(manager, &ParameterManager::_paramSetFailure);
    _mockLink->setParamSetFailureMode(MockLink::FailParamSetNoAck);
    gain->setRawValue(old * 1.1f);
    QTRY_COMPARE_WITH_TIMEOUT(_bridge->sets(), 1, 5000);
    _params.reset();
    QVERIFY(!ParameterTransfer::instance());
    QTRY_COMPARE(notWritten.count(), 1);                // the one on its way
    QCOMPARE(gain->rawValue().toFloat(), old);
    const int sets = _bridge->sets();

    manager->refreshParameter(kAutopilot, "MC_ROLLRATE_P");
    QTRY_COMPARE(notRead.count(), 1);
    gain->setRawValue(old * 1.2f);
    QTRY_COMPARE(notWritten.count(), 2);
    QCOMPARE(gain->rawValue().toFloat(), old);
    manager->refreshAllParameters();
    QTRY_VERIFY(manager->loadWarning().contains("has stopped"));
    QVERIFY(!manager->parametersCurrent());
    QVERIFY(manager->parametersReady());
    QVERIFY(!manager->pendingWrites());
    QTest::qWait(300);
    QVERIFY(_bridge->sets() <= sets + 2);               // what the engine had begun
    QCOMPARE(_bridge->byApp(), 0);
}

void EngineParamsTest::_engineFails_data()
{
    QTest::addColumn<QString>("when");
    QTest::newRow("before the parameters are read") << "before";
    QTest::newRow("while they are read") << "while";
    QTest::newRow("after that") << "after";
}

/// The connection comes to its end, the user reads of the error, and ParameterManager does not begin to ask for itself
void EngineParamsTest::_engineFails()
{
    QFETCH(const QString, when);
    expectLogMessage("DroneHub.EngineHost", QtCriticalMsg, QRegularExpression("has failed and stays off: broken on purpose"));
    const auto fail = [this]() { QVERIFY(_host->post([](EngineParts &) { throw std::runtime_error("broken on purpose"); })); };
    _startEngine();
    if (when == "while") {
        _bridge->onlySoMany(200);
    }
    _connect(MAV_AUTOPILOT_PX4, [this, when, fail]() {
        if (when == "before") {
            fail();
        } else if (when == "while") {
            (void) connect(_vehicle->parameterManager(), &ParameterManager::loadProgressChanged, _vehicle, [fail](float progress) {
                if (progress > 0) {
                    fail();
                }
            }, Qt::SingleShotConnection);
        }
    });
    QVERIFY(!QTest::currentTestFailed());
    ParameterManager *const manager = _vehicle->parameterManager();
    if (when == "after") {
        QVERIFY2(manager->parametersCurrent(), qPrintable(manager->loadWarning()));
        fail();
    }
    QTRY_VERIFY_WITH_TIMEOUT(manager->loadWarning().contains("broken on purpose"), 10000);
    QVERIFY(_host->state() == EngineHost::State::Failed);
    verifyExpectedLogMessage();
    QVERIFY(!manager->parametersCurrent());
    QCOMPARE(manager->parametersReady(), when == "after");

    QSignalSpy notRead(manager, &ParameterManager::_paramRequestReadFailure);
    manager->refreshParameter(kAutopilot, "SYS_AUTOSTART");
    QTRY_COMPARE(notRead.count(), 1);
    manager->refreshAllParameters();
    QTest::qWait(3 * ParameterManager::kTestNoNewParameterTimeoutMs / 2);
    QVERIFY(manager->loadWarning().contains("broken on purpose"));
    QVERIFY(!manager->parametersCurrent());
    QCOMPARE(_bridge->byApp(), 0);
}

void EngineParamsTest::_vehicleGoesWhileItIsRead()
{
    _startEngine();
    _bridge->onlySoMany(200);
    QSignalSpy vehicle(MultiVehicleManager::instance(), &MultiVehicleManager::activeVehicleChanged);
    _mockLink = startMock(MAV_AUTOPILOT_PX4);
    QVERIFY(_mockLink);
    (void) connect(_mockLink, &QObject::destroyed, this, [this]() { _mockLink = nullptr; });
    _bridge->attach(_mockLink);
    QTRY_VERIFY_WITH_TIMEOUT(!vehicle.isEmpty(), kWaitMsecs);
    _vehicle = MultiVehicleManager::instance()->activeVehicle();
    QVERIFY(_vehicle);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->parameterManager()->loadProgress() > 0, kWaitMsecs);
    QVERIFY(!_vehicle->parameterManager()->parametersReady());
    _vehicle->parameterManager()->refreshParameter(kAutopilot, "SYS_AUTOSTART");
    _bridge->detach();
    _disconnectMockLink();
    QTest::qWait(1000);         // the engine still says something of it
    QVERIFY(!MultiVehicleManager::instance()->activeVehicle());
}

/// The engine knows the parameters of the one before: none of them may be shown as those of this one
void EngineParamsTest::_theNextVehicleWithTheSameNumber()
{
    _startEngine();
    _connect(MAV_AUTOPILOT_PX4);
    QVERIFY(!QTest::currentTestFailed());
    QVERIFY(_vehicle->parameterManager()->parametersCurrent());
    const int id = _vehicle->id();
    _bridge->detach();
    _disconnectMockLink();
    _bridge->isAnotherOne();

    QStringList wrong;
    _connect(MAV_AUTOPILOT_ARDUPILOTMEGA, [this, &wrong]() {
        ParameterManager *const manager = _vehicle->parameterManager();
        (void) connect(manager, &ParameterManager::parametersCurrentChanged, _vehicle, [manager, &wrong]() {
            if (manager->parametersCurrent() && manager->parameterExists(kAutopilot, "SYS_AUTOSTART")) {
                wrong << "PX4";
            }
        });
    });
    QVERIFY(!QTest::currentTestFailed());
    QCOMPARE(_vehicle->id(), id);
    ParameterManager *const manager = _vehicle->parameterManager();
    QTRY_VERIFY_WITH_TIMEOUT(manager->parametersCurrent(), kWaitMsecs);
    QVERIFY(!manager->parameterExists(kAutopilot, "SYS_AUTOSTART"));
    QCOMPARE(wrong, QStringList());
    QCOMPARE(_bridge->byApp(), 0);
}
