#include "PlanSafety.h"

#include "ComplexMissionItem.h"
#include "Fact.h"
#include "FactMetaData.h"
#include "FenceGeometry.h"
#include "FlightPathSegment.h"
#include "GeoFenceController.h"
#include "MissionController.h"
#include "ParameterManager.h"
#include "PlanMasterController.h"
#include "QGCFenceCircle.h"
#include "QGCFencePolygon.h"
#include "QmlObjectListModel.h"
#include "RallyPoint.h"
#include "RallyPointController.h"
#include "Vehicle.h"
#include "VisualMissionItem.h"

#include <QtCore/QStringList>
#include <QtCore/QtMath>

using DroneHub::FenceGeometry;

namespace {
constexpr double kLowRally = 5.;    // m, lower than anything the way home could pass over
constexpr int kNamed = 3;

/// PX4 lets a vehicle be in any inclusion area. ArduPilot wants it in all of them unless FENCE_OPTIONS says otherwise.
bool anyInclusion(Vehicle *vehicle)
{
    if (!vehicle->apmFirmware()) {
        return true;
    }
    static const QString name = QStringLiteral("FENCE_OPTIONS");
    ParameterManager *const parameters = vehicle->parameterManager();
    return parameters && parameters->parametersReady() && parameters->parameterExists(ParameterManager::defaultComponentId, name)
        && (parameters->getParameter(ParameterManager::defaultComponentId, name)->rawValue().toInt() & 0x2);
}

QString listed(const QStringList &names)
{
    return names.count() <= kNamed ? names.join(QStringLiteral(", "))
                                   : names.first(kNamed).join(QStringLiteral(", ")) + QStringLiteral(" +%1").arg(names.count() - kNamed);
}
}

QString PlanSafety::warning(PlanMasterController *plan)
{
    if (!plan) {
        return QString();
    }
    MissionController *const mission = plan->missionController();
    GeoFenceController *const fence = plan->geoFenceController();
    QmlObjectListModel *const rallyPoints = plan->rallyPointController()->points();
    QStringList lines;

    QGeoCoordinate origin;
    QList<FenceGeometry::Area> areas;
    const auto local = [&origin](const QGeoCoordinate &coordinate) {
        constexpr double metersPerDegree = 111319.5;
        return QPointF((coordinate.longitude() - origin.longitude()) * metersPerDegree * qCos(qDegreesToRadians(origin.latitude())),
                       (coordinate.latitude() - origin.latitude()) * metersPerDegree);
    };
    for (int i = 0; i < fence->polygons()->count(); i++) {
        QGCFencePolygon *const polygon = fence->polygons()->value<QGCFencePolygon *>(i);
        const QList<QGeoCoordinate> corners = polygon ? polygon->coordinateList() : QList<QGeoCoordinate>();
        if (corners.count() < 3) {
            continue;
        }
        if (!origin.isValid()) {
            origin = corners.first();
        }
        FenceGeometry::Area area;
        area.inclusion = polygon->inclusion();
        for (const QGeoCoordinate &corner : corners) {
            area.polygon.append(local(corner));
        }
        areas.append(area);
    }
    for (int i = 0; i < fence->circles()->count(); i++) {
        QGCFenceCircle *const circle = fence->circles()->value<QGCFenceCircle *>(i);
        if (!circle || !circle->center().isValid()) {
            continue;
        }
        if (!origin.isValid()) {
            origin = circle->center();
        }
        FenceGeometry::Area area;
        area.inclusion = circle->inclusion();
        area.center = local(circle->center());
        area.radius = circle->radius()->rawValue().toDouble();
        areas.append(area);
    }
    const FenceGeometry geometry(areas, anyInclusion(plan->managerVehicle()));

    if (!geometry.isEmpty()) {
        QStringList outside;
        const auto waysAllowed = [&geometry, &local](QmlObjectListModel *segments) {
            for (int i = 0; i < segments->count(); i++) {
                const FlightPathSegment *const segment = segments->value<FlightPathSegment *>(i);
                if (segment && segment->coordinate1().isValid() && segment->coordinate2().isValid()
                        && !geometry.allows(local(segment->coordinate1()), local(segment->coordinate2()))) {
                    return false;
                }
            }
            return true;
        };
        if (mission->containsItems() && mission->plannedHomePosition().isValid() && !geometry.allows(local(mission->plannedHomePosition()))) {
            outside.append(tr("home"));
        }
        QmlObjectListModel *const items = mission->visualItems();
        for (int i = 1; items && i < items->count(); i++) {
            VisualMissionItem *const item = items->value<VisualMissionItem *>(i);
            if (!item || !item->specifiesCoordinate() || item->isStandaloneCoordinate()) {
                continue;
            }
            ComplexMissionItem *const complex = qobject_cast<ComplexMissionItem *>(item);
            const bool fine = complex ? waysAllowed(complex->flightPathSegments())
                                      : !item->coordinate().isValid() || geometry.allows(local(item->coordinate()));
            if (!fine) {
                outside.append(QStringLiteral("%1 %2").arg(item->sequenceNumber()).arg(item->commandName()));
            }
        }
        if (!outside.isEmpty()) {
            lines.append(tr("Outside the GeoFence: %1").arg(listed(outside)));
        } else if (!waysAllowed(mission->simpleFlightPathSegments())) {
            lines.append(tr("The way between two waypoints leaves the GeoFence"));
        }
    }

    QStringList rallyOutside;
    QStringList rallyLow;
    for (int i = 0; i < rallyPoints->count(); i++) {
        const RallyPoint *const point = rallyPoints->value<RallyPoint *>(i);
        if (!point) {
            continue;
        }
        if (!geometry.isEmpty() && !geometry.allows(local(point->coordinate()))) {
            rallyOutside.append(QString::number(i + 1));
        }
        if (point->coordinate().altitude() < kLowRally) {
            rallyLow.append(QString::number(i + 1));
        }
    }
    if (!rallyOutside.isEmpty()) {
        lines.append(tr("Rally point outside the GeoFence: %1").arg(listed(rallyOutside)));
    }
    if (!rallyLow.isEmpty()) {
        lines.append(tr("Rally point lower than %1 %2: %3")
                         .arg(FactMetaData::metersToAppSettingsVerticalDistanceUnits(kLowRally).toDouble(), 0, 'f', 0)
                         .arg(FactMetaData::appSettingsVerticalDistanceUnitsString(), listed(rallyLow)));
    }
    return lines.join(QLatin1Char('\n'));
}
