#pragma once

#include <QtCore/QCoreApplication>
#include <QtCore/QString>

class PlanMasterController;
class Vehicle;

/// What in a plan contradicts its own geofence and rally points. The vehicle finds that out in the air only.
class PlanSafety
{
    Q_DECLARE_TR_FUNCTIONS(PlanSafety)

public:
    /// Translated lines for the pilot, empty when there is nothing to say. Main thread.
    static QString warning(PlanMasterController *plan);
    /// PX4 lets a vehicle be in any inclusion area. ArduPilot wants it in all of them unless FENCE_OPTIONS says otherwise: also when
    /// it is not sure that the vehicle still has that value
    static bool anyInclusion(Vehicle *vehicle);
};
