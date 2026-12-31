#pragma once

// Only for the .cc files of the tests, first of all as EnginePlansWorld.h
#include "EnginePlansWorld.h"

/// The eighth digit of the positions is 2: cut off or rounded, it is the same step of 1e-7, and the old way cuts it off.
/// As the Plan View makes it: item 0 is the home position, also for PX4, where PlanManager takes it away and counts again
inline QList<MissionItem *> planned(int waypoints = 3, const QGeoCoordinate &home = {42.66000032, 44.64000012, 1750.25})
{
    QList<MissionItem *> items;
    const auto add = [&items](MAV_CMD command, MAV_FRAME frame, double p1, double p2, double p3, double p4, double x, double y, double z, bool goesOn = true) {
        items << new MissionItem(int(items.count()), command, frame, p1, p2, p3, p4, x, y, z, goesOn, false);
    };
    add(MAV_CMD_NAV_WAYPOINT, MAV_FRAME_GLOBAL, 0, 0, 0, 0, home.latitude(), home.longitude(), home.altitude());
    add(MAV_CMD_NAV_TAKEOFF, MAV_FRAME_GLOBAL_RELATIVE_ALT, 0, 0, 0, 0, 42.66000072, 44.64000092, 20);
    for (int i = 0; i < waypoints; ++i) {
        add(MAV_CMD_NAV_WAYPOINT, MAV_FRAME_GLOBAL_RELATIVE_ALT, 1.5, 0, 0, 0, -33.70000012 - i * 1e-4, -70.60000032 - i * 1e-4, 30.5 + i, i != 1);
    }
    add(MAV_CMD_DO_JUMP, MAV_FRAME_MISSION, 2, 3, 0, 0, 0, 0, 0);
    add(MAV_CMD_DO_CHANGE_SPEED, MAV_FRAME_MISSION, 1, 4.5, -1, 0, 0, 0, 0);
    return items;
}

inline void sendFence(GeoFenceManager *manager, double radius)
{
    QmlObjectListModel polygons, circles;
    QGCFencePolygon polygon(true);
    polygon.appendVertex(QGeoCoordinate(42.66000012, 44.64000032));
    polygon.appendVertex(QGeoCoordinate(42.66100012, 44.64000032));
    polygon.appendVertex(QGeoCoordinate(42.66100012, 44.64100032));
    polygons.append(&polygon);
    QGCFenceCircle circle(QGeoCoordinate(42.66000112, 44.64000132), radius, false);
    circles.append(&circle);
    manager->sendToVehicle(QGeoCoordinate(), polygons, circles);
}

/// What a manager says to the screens. Those of the geofence and of the rally points have signals of their own
inline QStringList saidBy(QObject *manager, const std::function<void()> &begin)
{
    QStringList said;
    QObject context;
    const auto hears = [&said, &context](auto *one) {
        using Manager = std::remove_pointer_t<decltype(one)>;
        QObject::connect(one, &Manager::sendComplete, &context, [&said](bool error) { said << (error ? "not sent" : "sent"); });
        QObject::connect(one, &Manager::removeAllComplete, &context, [&said](bool error) { said << (error ? "not erased" : "erased"); });
        QObject::connect(one, &Manager::error, &context, [&said](int, const QString &text) { said << "error: " + text; });
    };
    if (auto *const fence = qobject_cast<GeoFenceManager *>(manager)) {
        hears(fence);
        QObject::connect(fence, &GeoFenceManager::vehicleChecked, &context, [&said](int result) { said << QString("checked %1").arg(result); });
    } else if (auto *const rally = qobject_cast<RallyPointManager *>(manager)) {
        hears(rally);
    } else {
        hears(qobject_cast<PlanManager *>(manager));
    }
    begin();
    (void) QTest::qWaitFor([&said]() { return std::any_of(said.begin(), said.end(), [](const QString &one) { return one.endsWith("sent") || one.endsWith("erased"); }); },
                           kWaitMsecs);
    QTest::qWait(300);
    return said;
}
