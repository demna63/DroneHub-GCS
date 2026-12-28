#pragma once

#include "QmlUITestBase.h"

/// The list of actions in the Fly view has no command that the autopilot refuses, and its toolbar says when parameters are missing
class FlyActionsUITest : public QmlUITestBase
{
    Q_OBJECT

private slots:
    void _refusedByPx4OnlyForArduPilot_data();
    void _refusedByPx4OnlyForArduPilot();
    void _bundledActionsThatPx4Refuses();
    void _incompleteParametersStayInTheToolbar();
};
