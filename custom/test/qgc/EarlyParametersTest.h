#pragma once

#include "BaseClasses/VehicleTestManualConnect.h"

/// Parameters that come before the app has asked for them do not stop the connection
class EarlyParametersTest : public VehicleTestManualConnect
{
    Q_OBJECT

private slots:
    void init() override;
    void _connectionIsCompleted_data();
    void _connectionIsCompleted();
};
