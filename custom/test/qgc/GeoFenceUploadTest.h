#pragma once

#include "BaseClasses/VehicleTestManualConnect.h"

/// The end of a geofence transfer: what stays when it cannot be read back, and that who waits for a signal gets one
class GeoFenceUploadTest : public VehicleTestManualConnect
{
    Q_OBJECT

private slots:
    void init() override;
    void _sentStaysWhenNotReadBack();
    void _secondUploadIsAnswered();
    void _loadDuringUploadIsAnswered();
    void _loadDuringLoadWaitsForIt();

private:
    void _connect();
};
