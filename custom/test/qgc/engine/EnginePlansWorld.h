#pragma once

// Only for the .cc files of the tests of EnginePlans: a link between the engine and the simulated vehicle, and plans for that
#include "MAVLinkLib.h"

#include <asio/post.hpp>

#include "EngineParts.h"

#include "EnginePlansFixture.h"

#include "EngineHost.h"
#include "EnginePlans.h"
#include "GeoFenceManager.h"
#include "LinkManager.h"
#include "MissionCommandTree.h"
#include "MissionManager.h"
#include "MockLink.h"
#include "MultiVehicleManager.h"
#include "QGCFenceCircle.h"
#include "QGCFencePolygon.h"
#include "QmlObjectListModel.h"
#include "RallyPointManager.h"
#include "Vehicle.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QMap>
#include <QtCore/QRegularExpression>
#include <QtCore/QScopeGuard>
#include <QtCore/QXmlStreamReader>
#include <QtTest/QSignalSpy>
#include <QtTest/QTest>

#include <atomic>
#include <cmath>
#include <functional>
#include <limits>
#include <mutex>
#include <stdexcept>

namespace planworld {

inline constexpr int kWaitMsecs = 60000;       // the engine asks 7 times, for 35 s, before it gives up
inline constexpr uint8_t kOtherStation = 200;
inline constexpr MAV_MISSION_TYPE kParts[] = {MAV_MISSION_TYPE_MISSION, MAV_MISSION_TYPE_FENCE, MAV_MISSION_TYPE_RALLY};

inline bool ofMissionProtocol(uint32_t id)
{
    switch (id) {
    case MAVLINK_MSG_ID_MISSION_REQUEST_LIST:
    case MAVLINK_MSG_ID_MISSION_REQUEST_INT:
    case MAVLINK_MSG_ID_MISSION_REQUEST:
    case MAVLINK_MSG_ID_MISSION_COUNT:
    case MAVLINK_MSG_ID_MISSION_ITEM_INT:
    case MAVLINK_MSG_ID_MISSION_ITEM:
    case MAVLINK_MSG_ID_MISSION_CLEAR_ALL:
    case MAVLINK_MSG_ID_MISSION_ACK:
        return true;
    default:
        return false;
    }
}

inline int missionMessagesIn(const char *data, qsizetype size)
{
    int count = 0;
    dh::Decoder().feed(std::span(reinterpret_cast<const uint8_t *>(data), size_t(size)), [&count](const mavlink_message_t &message) {
        count += ofMissionProtocol(message.msgid) && message.sysid != kOtherStation;
    });
    return count;
}

}  // namespace planworld
using namespace planworld;

/// Between the engine and a MockLink, which has a thread of its own, as the engine has. It counts who sends what
class MockBridge
{
public:
    struct Shared
    {
        std::mutex mutex;
        dh::Transport::Handler *handler = nullptr;
        asio::io_context *loop = nullptr;
        std::weak_ptr<Shared> self;
        MockLink *mock = nullptr;
        std::atomic<bool> broken = false;       ///< nothing gets through, in both directions
        std::atomic<int> byEngine = 0;          ///< messages of the mission protocol
        std::atomic<int> byAll = 0;
    };

    ~MockBridge() { detach(); }

    /// The link as the engine sees it. It may be there before the vehicle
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
            asio::post(*shared->loop, [shared, data]() {
                if (shared->handler) {
                    shared->handler->received(std::span(reinterpret_cast<const uint8_t *>(data.constData()), size_t(data.size())));
                }
            });
        }, Qt::DirectConnection);
        _connections << QObject::connect(mock, &MockLink::writeBytesQueuedSignal, mock, [shared = _shared](const QByteArray &data) {
            shared->byAll += missionMessagesIn(data.constData(), data.size());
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

    void breaks(bool broken) { _shared->broken = broken; }
    int byEngine() const { return _shared->byEngine; }
    int byApp() const { return _shared->byAll - _shared->byEngine; }

private:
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
                _shared->byEngine += missionMessagesIn(reinterpret_cast<const char *>(data.data()), qsizetype(data.size()));
                _shared->mock->writeBytesThreadSafe(reinterpret_cast<const char *>(data.data()), int(data.size()));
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

    std::shared_ptr<Shared> _shared = std::make_shared<Shared>();
    QList<QMetaObject::Connection> _connections;
};

namespace planworld {

inline mavlink_mission_item_int_t item(uint16_t command, uint8_t frame, int32_t x, int32_t y, float z, std::array<float, 4> params = {}, uint8_t autocontinue = 1)
{
    mavlink_mission_item_int_t values{};
    values.command = command;
    values.frame = frame;
    values.x = x;
    values.y = y;
    values.z = z;
    values.param1 = params[0];
    values.param2 = params[1];
    values.param3 = params[2];
    values.param4 = params[3];
    values.autocontinue = autocontinue;
    return values;
}

using Raw = QList<mavlink_mission_item_int_t>;

/// As the vehicle itself numbers them. In each something that is easily lost on the way: the south and the west, the last digit of a
/// position, NaN, a frame without a position, a target of DO_JUMP
inline Raw missionOf(MAV_AUTOPILOT autopilot, int waypoints = 3)
{
    const float none = std::numeric_limits<float>::quiet_NaN();
    Raw items;
    if (autopilot == MAV_AUTOPILOT_ARDUPILOTMEGA) {
        items << item(MAV_CMD_NAV_WAYPOINT, MAV_FRAME_GLOBAL, 426600001, 446400003, 1750.25f);
    }
    items << item(MAV_CMD_NAV_TAKEOFF, MAV_FRAME_GLOBAL_RELATIVE_ALT, 426600007, 446400009, 20, {0, 0, 0, none});
    for (int i = 0; i < waypoints; ++i) {
        items << item(MAV_CMD_NAV_WAYPOINT, MAV_FRAME_GLOBAL_RELATIVE_ALT_INT, -337000001 - i, -706000003 - 7 * i, 30.5f + i, {1.5f, 0, 0, none}, i != 1);
    }
    items << item(MAV_CMD_DO_JUMP, MAV_FRAME_MISSION, 0, 0, 0, {2, 3, 0, 0});
    items << item(MAV_CMD_DO_CHANGE_SPEED, MAV_FRAME_MISSION, 5, 6, 7, {1, 4.5f, -1, 0});
    return items;
}
inline Raw fenceOf(int vertices = 4)
{
    Raw items;
    for (int i = 0; i < vertices; ++i) {
        items << item(MAV_CMD_NAV_FENCE_POLYGON_VERTEX_INCLUSION, MAV_FRAME_GLOBAL, 426600001 + 1000 * i * i, 446400003 + 1000 * i, 0, {float(vertices)});
    }
    return items << item(MAV_CMD_NAV_FENCE_CIRCLE_EXCLUSION, MAV_FRAME_GLOBAL, 426600011, 446400013, 0, {12.5f});
}
inline Raw rallyOf()
{
    return {item(MAV_CMD_NAV_RALLY_POINT, MAV_FRAME_GLOBAL_RELATIVE_ALT, 426600021, 446400023, 40.5f),
            item(MAV_CMD_NAV_RALLY_POINT, MAV_FRAME_GLOBAL_RELATIVE_ALT, -426600025, -446400027, 41)};
}

/// Puts it into the simulated vehicle, as from another station
inline void put(MockLink *mock, MAV_MISSION_TYPE part, const Raw &items)
{
    const auto send = [mock](const mavlink_message_t &message) {
        uint8_t buffer[MAVLINK_MAX_PACKET_LEN];
        const int size = mavlink_msg_to_send_buffer(buffer, &message);
        mock->writeBytesThreadSafe(reinterpret_cast<const char *>(buffer), size);
    };
    mavlink_message_t message;
    (void) mavlink_msg_mission_count_pack(kOtherStation, 1, &message, uint8_t(mock->vehicleId()), MAV_COMP_ID_AUTOPILOT1, uint16_t(items.count()), part, 0);
    send(message);
    for (int i = 0; i < items.count(); ++i) {
        mavlink_mission_item_int_t values = items[i];
        values.target_system = uint8_t(mock->vehicleId());
        values.target_component = MAV_COMP_ID_AUTOPILOT1;
        values.seq = uint16_t(i);
        values.mission_type = part;
        (void) mavlink_msg_mission_item_int_encode(kOtherStation, 1, &message, &values);
        send(message);
    }
    QTest::qWait(200);
}

inline QStringList textOf(const QList<MissionItem *> &items)
{
    QStringList all;
    const auto number = [](double value) { return std::isnan(value) ? QStringLiteral("nan") : QString::number(value, 'g', 17); };
    for (const MissionItem *const one : items) {
        all << QStringList{QString::number(one->sequenceNumber()), QString::number(one->command()), QString::number(one->frame()),
                           number(one->param1()), number(one->param2()), number(one->param3()), number(one->param4()),
                           number(one->param5()), number(one->param6()), number(one->param7()), QString::number(one->autoContinue())}.join(' ');
    }
    return all;
}

inline PlanManager *managerOf(Vehicle *vehicle, MAV_MISSION_TYPE part)
{
    switch (part) {
    case MAV_MISSION_TYPE_FENCE:
        return vehicle->geoFenceManager();
    case MAV_MISSION_TYPE_RALLY:
        return vehicle->rallyPointManager();
    default:
        return vehicle->missionManager();
    }
}

/// What a PlanManager says, in its order. Of the progress only that it does not go back
class Signals
{
public:
    explicit Signals(PlanManager *manager)
    {
        QObject::connect(manager, &PlanManager::inProgressChanged, &_context, [this](bool on) { said << (on ? "begins" : "ends"); });
        QObject::connect(manager, &PlanManager::error, &_context, [this](int, const QString &text) { said << "error"; errors << text; });
        QObject::connect(manager, &PlanManager::newMissionItemsAvailable, &_context, [this](bool) { said << "items"; });
        QObject::connect(manager, &PlanManager::sendComplete, &_context, [this](bool error) { said << (error ? "not sent" : "sent"); });
        QObject::connect(manager, &PlanManager::removeAllComplete, &_context, [this](bool error) { said << (error ? "not erased" : "erased"); });
        QObject::connect(manager, &PlanManager::progressPctChanged, &_context, [this](double progress) {
            back = back || progress < last;
            last = progress;
        });
    }
    QStringList said, errors;
    double last = 0;
    bool back = false;

private:
    QObject _context;
};

/// The base class: the managers of the geofence and of the rally points hide some of these
inline bool readWith(PlanManager *manager)
{
    static_cast<PlanManager *>(manager)->loadFromVehicle();
    return QTest::qWaitFor([manager]() { return !manager->PlanManager::inProgress(); }, kWaitMsecs);
}

}  // namespace planworld
