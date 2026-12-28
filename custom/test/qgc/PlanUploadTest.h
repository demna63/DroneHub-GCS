#pragma once

#include "BaseClasses/VehicleTestManualConnect.h"

#include "MockLinkMissionItemHandler.h"

#include <memory>

class PlanMasterController;

/// A plan of three parts goes to the vehicle and one of them fails: the others go all the same, it never looks like a success,
/// and the user sees that the plan in the vehicle is incomplete until all of it is there
class PlanUploadTest : public VehicleTestManualConnect
{
    Q_OBJECT

private slots:
    void init() override;
    void _onePartFails_data();
    void _onePartFails();
    void _allPartsFail();
    void _clearedPlanIsNotIncomplete();
    void _partThatTheVehicleDoesNotSupport();
    void _openedPlanHasCommandsThatPX4Refuses_data();
    void _openedPlanHasCommandsThatPX4Refuses();

private:
    std::unique_ptr<PlanMasterController> _connectAndPlan();
    /// The vehicle refuses the parts in `parts` ("mission", "fence", "rally"), then the upload is over
    void _uploadRefusing(PlanMasterController &plan, const QStringList &parts);
};
