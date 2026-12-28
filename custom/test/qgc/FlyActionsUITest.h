#pragma once

#include "QmlUITestBase.h"

/// The list of actions in the Fly view has no command that the autopilot refuses
class FlyActionsUITest : public QmlUITestBase
{
    Q_OBJECT

private slots:
    void _servoOnlyForArduPilot_data();
    void _servoOnlyForArduPilot();
};
