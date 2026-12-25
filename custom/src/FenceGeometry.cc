#include "FenceGeometry.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace DroneHub {

namespace {
constexpr double kStep = 5.;        // m
constexpr int kMaxSteps = 2000;
constexpr double kTolerance = 0.5;  // m, a waypoint on the line of the fence is not a mistake

double cross(const QPointF &a, const QPointF &b, const QPointF &c)
{
    return (b.x() - a.x()) * (c.y() - a.y()) - (b.y() - a.y()) * (c.x() - a.x());
}

double distance(const QPointF &point, const QPointF &from, const QPointF &to)
{
    const QPointF way = to - from;
    const double length = QPointF::dotProduct(way, way);
    const double t = length > 0. ? std::clamp(QPointF::dotProduct(point - from, way) / length, 0., 1.) : 0.;
    const QPointF gap = point - (from + way * t);
    return std::hypot(gap.x(), gap.y());
}
}

bool FenceGeometry::_contains(const Area &area, const QPointF &point)
{
    // The tolerance always goes in favour of the plan: a larger inclusion, a smaller exclusion
    const double tolerance = area.inclusion ? kTolerance : -kTolerance;
    if (area.polygon.isEmpty()) {
        return std::hypot(point.x() - area.center.x(), point.y() - area.center.y()) <= area.radius + tolerance;
    }
    bool inside = false;
    double edge = std::numeric_limits<double>::max();
    const qsizetype count = area.polygon.size();
    for (qsizetype i = 0, j = count - 1; i < count; j = i++) {
        const QPointF &a = area.polygon[i];
        const QPointF &b = area.polygon[j];
        if (((a.y() > point.y()) != (b.y() > point.y()))
                && (point.x() < (b.x() - a.x()) * (point.y() - a.y()) / (b.y() - a.y()) + a.x())) {
            inside = !inside;
        }
        edge = std::min(edge, distance(point, a, b));
    }
    return edge <= kTolerance ? area.inclusion : inside;
}

bool FenceGeometry::_touches(const Area &area, const QPointF &from, const QPointF &to)
{
    if (area.polygon.isEmpty()) {
        return distance(area.center, from, to) <= area.radius - kTolerance;
    }
    const qsizetype count = area.polygon.size();
    for (qsizetype i = 0, j = count - 1; i < count; j = i++) {
        const QPointF &a = area.polygon[i];
        const QPointF &b = area.polygon[j];
        if ((cross(from, to, a) * cross(from, to, b) < 0.) && (cross(a, b, from) * cross(a, b, to) < 0.)) {
            return true;
        }
    }
    return _contains(area, from) || _contains(area, to);
}

bool FenceGeometry::allows(const QPointF &point) const
{
    bool hasInclusion = false;
    bool inOne = false;
    for (const Area &area : _areas) {
        const bool inside = _contains(area, point);
        if (!area.inclusion) {
            if (inside) {
                return false;
            }
            continue;
        }
        hasInclusion = true;
        inOne = inOne || inside;
        if (!inside && !_any) {
            return false;
        }
    }
    return !hasInclusion || inOne;
}

bool FenceGeometry::allows(const QPointF &from, const QPointF &to) const
{
    for (const Area &area : _areas) {
        if (!area.inclusion && _touches(area, from, to)) {
            return false;
        }
    }
    const QPointF way = to - from;
    const int steps = std::clamp(static_cast<int>(std::ceil(std::hypot(way.x(), way.y()) / kStep)), 1, kMaxSteps);
    for (int i = 0; i <= steps; i++) {
        if (!allows(from + way * (static_cast<double>(i) / steps))) {
            return false;
        }
    }
    return true;
}

} // namespace DroneHub
