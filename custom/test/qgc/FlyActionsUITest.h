#pragma once

#include "QmlUITestBase.h"

/// The list of actions in the Fly view has no command that the autopilot refuses
class FlyActionsUITest : public QmlUITestBase
{
    Q_OBJECT

private slots:
    void _refusedByPx4OnlyForArduPilot_data();
    void _refusedByPx4OnlyForArduPilot();
    void _bundledActionsThatPx4Refuses();
};
