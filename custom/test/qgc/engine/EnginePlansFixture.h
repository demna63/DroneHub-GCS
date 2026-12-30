#pragma once

#include "BaseClasses/VehicleTestManualConnect.h"

#include <memory>

class EngineHost;
class EnginePlans;
class MockBridge;

/// The engine talks to the same simulated vehicle as the app, over a link that the test makes. No Q_OBJECT: it has nothing new for moc
class EnginePlansFixture : public VehicleTestManualConnect
{
public:
    explicit EnginePlansFixture(QObject *parent = nullptr);
    ~EnginePlansFixture() override;

protected:
    void init() override;
    void cleanup() override;

    /// The engine and its way to the vehicle. Before the vehicle: a PlanManager decides when it is created
    void _startEngine();
    /// Waits for the vehicle, and until the app has read its plan for the first time
    void _connect(MAV_AUTOPILOT autopilot);

    std::unique_ptr<EngineHost> _host;
    std::unique_ptr<EnginePlans> _plans;
    std::unique_ptr<MockBridge> _bridge;
};
