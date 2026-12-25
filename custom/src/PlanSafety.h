#pragma once

#include <QtCore/QCoreApplication>
#include <QtCore/QString>

class PlanMasterController;

/// What in a plan contradicts its own geofence and rally points. The vehicle finds that out in the air only.
class PlanSafety
{
    Q_DECLARE_TR_FUNCTIONS(PlanSafety)

public:
    /// Translated lines for the pilot, empty when there is nothing to say. Main thread.
    static QString warning(PlanMasterController *plan);
};
