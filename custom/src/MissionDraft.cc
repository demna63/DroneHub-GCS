#include "MissionDraft.h"

#include <QtCore/QtMath>

#include <algorithm>
#include <cmath>

namespace {

// MAV_CMD and MAV_FRAME, as in the .plan files that QGC writes
constexpr int kWaypoint = 16;
constexpr int kReturn = 20;
constexpr int kLand = 21;
constexpr int kTakeoff = 22;
constexpr int kChangeSpeed = 178;
constexpr int kFrameMission = 2;
constexpr int kFrameRelative = 3;
constexpr int kAltitudeAboveHome = 1;

/// Reads a number inside [low, high]; anything else gives a message
QString readNumber(const QJsonObject &object, const char *key, double low, double high, double &value)
{
    const QJsonValue entry = object.value(QLatin1String(key));
    if (!entry.isDouble() || !std::isfinite(entry.toDouble())) {
        return QStringLiteral("%1 must be a number").arg(QLatin1String(key));
    }
    value = entry.toDouble();
    if (value < low || value > high) {
        return QStringLiteral("%1 must be within %2 and %3").arg(QLatin1String(key)).arg(low).arg(high);
    }
    return QString();
}

} // namespace

double MissionDraft::metersBetween(const Position &a, const Position &b)
{
    constexpr double kEarthRadius = 6371008.8;
    const double latitudeA = qDegreesToRadians(a.latitude);
    const double latitudeB = qDegreesToRadians(b.latitude);
    const double halfLatitude = std::sin((latitudeB - latitudeA) / 2.);
    const double halfLongitude = std::sin(qDegreesToRadians(b.longitude - a.longitude) / 2.);
    const double h = halfLatitude * halfLatitude + std::cos(latitudeA) * std::cos(latitudeB) * halfLongitude * halfLongitude;
    return 2. * kEarthRadius * std::asin(std::min(1., std::sqrt(h)));
}

QString MissionDraft::parse(const QJsonObject &arguments, const std::optional<Position> &home)
{
    *this = MissionDraft();

    _title = arguments.value(QLatin1String("title")).toString().simplified();
    if (_title.isEmpty() || _title.length() > kMaxTitle) {
        return QStringLiteral("title must have 1 to %1 characters").arg(kMaxTitle);
    }
    _reason = arguments.value(QLatin1String("reason")).toString().simplified();
    if (_reason.length() > kMaxReason) {
        return QStringLiteral("reason must have at most %1 characters").arg(kMaxReason);
    }

    QString problem = readNumber(arguments, "takeoff_altitude_m", kMinAltitude, kMaxAltitude, _takeoffAltitude);
    if (!problem.isEmpty()) {
        return problem;
    }
    if (arguments.contains(QLatin1String("speed_m_s"))) {
        problem = readNumber(arguments, "speed_m_s", 0.5, kMaxSpeed, _speed);
        if (!problem.isEmpty()) {
            return problem;
        }
    }

    const QString finish = arguments.value(QLatin1String("finish")).toString();
    if (finish == QLatin1String("return")) {
        _finish = Finish::Return;
    } else if (finish == QLatin1String("land")) {
        _finish = Finish::Land;
    } else if (finish == QLatin1String("hold")) {
        _finish = Finish::Hold;
    } else {
        return QStringLiteral("finish must be return, land or hold");
    }

    const QJsonArray waypoints = arguments.value(QLatin1String("waypoints")).toArray();
    if (waypoints.isEmpty() || waypoints.count() > kMaxWaypoints) {
        return QStringLiteral("give 1 to %1 waypoints").arg(kMaxWaypoints);
    }
    _highest = _takeoffAltitude;
    _waypoints.reserve(waypoints.count());
    for (const QJsonValue &entry : waypoints) {
        const QJsonObject object = entry.toObject();
        Waypoint waypoint;
        const auto check = [&](const char *key, double low, double high, double &value) {
            if (problem.isEmpty()) {
                problem = readNumber(object, key, low, high, value);
            }
        };
        check("latitude", -90., 90., waypoint.position.latitude);
        check("longitude", -180., 180., waypoint.position.longitude);
        check("altitude_m", kMinAltitude, kMaxAltitude, waypoint.altitude);
        if (object.contains(QLatin1String("hold_s"))) {
            check("hold_s", 0., kMaxHold, waypoint.hold);
        }
        if (!problem.isEmpty()) {
            return QStringLiteral("waypoint %1: %2").arg(_waypoints.count() + 1).arg(problem);
        }
        _waypoints.append(waypoint);
    }

    _home = home.value_or(_waypoints.constFirst().position);
    Position last = _home;
    for (qsizetype i = 0; i < _waypoints.count(); i++) {
        const Waypoint &waypoint = _waypoints.at(i);
        const double fromHome = metersBetween(_home, waypoint.position);
        if (fromHome > kMaxFromHome) {
            return QStringLiteral("waypoint %1 is %2 km from home, the limit is %3 km; check latitude and longitude")
                .arg(i + 1).arg(fromHome / 1000., 0, 'f', 0).arg(kMaxFromHome / 1000.);
        }
        _distance += metersBetween(last, waypoint.position);
        _farthest = std::max(_farthest, fromHome);
        _highest = std::max(_highest, waypoint.altitude);
        last = waypoint.position;
    }
    if (_finish == Finish::Return) {
        _distance += metersBetween(last, _home);
    }
    return QString();
}

QJsonArray MissionDraft::planItems() const
{
    QJsonArray items;
    const auto add = [&items](int command, int frame, const QJsonArray &params, bool hasAltitude) {
        QJsonObject item{
            { QStringLiteral("type"), QStringLiteral("SimpleItem") },
            { QStringLiteral("autoContinue"), true },
            { QStringLiteral("command"), command },
            { QStringLiteral("doJumpId"), items.count() + 1 },
            { QStringLiteral("frame"), frame },
            { QStringLiteral("params"), params },
        };
        if (hasAltitude) {
            item.insert(QStringLiteral("AMSLAltAboveTerrain"), QJsonValue::Null);
            item.insert(QStringLiteral("Altitude"), params.at(6));
            item.insert(QStringLiteral("AltitudeMode"), kAltitudeAboveHome);
        }
        items.append(item);
    };

    // null = the vehicle keeps its own heading
    add(kTakeoff, kFrameRelative, { 0, 0, 0, QJsonValue::Null, _home.latitude, _home.longitude, _takeoffAltitude }, true);
    if (_speed > 0.) {
        add(kChangeSpeed, kFrameMission, { 1, _speed, -1, 0, 0, 0, 0 }, false);
    }
    for (const Waypoint &waypoint : _waypoints) {
        add(kWaypoint, kFrameRelative,
            { waypoint.hold, 0, 0, QJsonValue::Null, waypoint.position.latitude, waypoint.position.longitude, waypoint.altitude }, true);
    }
    if (_finish == Finish::Return) {
        add(kReturn, kFrameMission, { 0, 0, 0, 0, 0, 0, 0 }, false);
    } else if (_finish == Finish::Land && !_waypoints.isEmpty()) {
        const Position &last = _waypoints.constLast().position;
        add(kLand, kFrameRelative, { 0, 0, 0, QJsonValue::Null, last.latitude, last.longitude, 0 }, true);
    }
    return items;
}
