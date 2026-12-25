#pragma once

#include <QtCore/QList>
#include <QtCore/QPointF>

#include <utility>

namespace DroneHub {

/// Geofence as a map in meters around any origin. No QGC dependency, see custom/test/tst_FenceGeometry.cc.
class FenceGeometry
{
public:
    struct Area {
        bool inclusion = true;
        QList<QPointF> polygon;     ///< empty for a circle
        QPointF center;
        double radius = 0.;
    };

    /// @param anyInclusion a point may be in any of the inclusion areas (PX4), otherwise in all of them (ArduPilot)
    FenceGeometry(QList<Area> areas, bool anyInclusion) : _areas(std::move(areas)), _any(anyInclusion) { }

    bool isEmpty() const { return _areas.isEmpty(); }
    bool allows(const QPointF &point) const;
    /// The straight way between two points, looked at every 5 m and exactly for the exclusion areas
    bool allows(const QPointF &from, const QPointF &to) const;

private:
    static bool _contains(const Area &area, const QPointF &point);
    static bool _touches(const Area &area, const QPointF &from, const QPointF &to);

    QList<Area> _areas;
    bool _any;
};

} // namespace DroneHub
