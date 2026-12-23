#pragma once

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QString>

#include <optional>

/// A multirotor mission as Claude describes it (tool draft_mission): checked and turned into the items
/// of a .plan file. No QGC dependency, see custom/test/tst_MissionDraft.cc.
class MissionDraft
{
public:
    struct Position {
        double latitude = 0.;
        double longitude = 0.;
    };
    enum class Finish { Return, Land, Hold };

    /// Fills the draft. Returns what is wrong (English, for Claude), empty when all is well.
    /// @param home where the vehicle takes off; without it the first waypoint counts as home
    QString parse(const QJsonObject &arguments, const std::optional<Position> &home);

    QString title() const { return _title; }
    QString reason() const { return _reason; }
    Finish finish() const { return _finish; }
    int waypointCount() const { return static_cast<int>(_waypoints.count()); }
    Position home() const { return _home; }
    double speed() const { return _speed; }                 ///< m/s, 0 = the vehicle's own
    double distance() const { return _distance; }           ///< m, from home over all waypoints, and back for Return
    double farthest() const { return _farthest; }           ///< m from home
    double highest() const { return _highest; }             ///< m above home

    /// "items" of the mission in a .plan file
    QJsonArray planItems() const;

    static double metersBetween(const Position &a, const Position &b);

    static constexpr int    kMaxWaypoints = 200;
    static constexpr int    kMaxTitle = 60;
    static constexpr int    kMaxReason = 300;
    static constexpr double kMinAltitude = 2.;
    static constexpr double kMaxAltitude = 500.;
    static constexpr double kMaxFromHome = 20000.;
    static constexpr double kMaxSpeed = 30.;
    static constexpr double kMaxHold = 600.;

private:
    struct Waypoint {
        Position position;
        double   altitude = 0.;
        double   hold = 0.;
    };

    QString         _title;
    QString         _reason;
    Position        _home;
    QList<Waypoint> _waypoints;
    Finish          _finish = Finish::Return;
    double          _takeoffAltitude = 0.;
    double          _speed = 0.;
    double          _distance = 0.;
    double          _farthest = 0.;
    double          _highest = 0.;
};
