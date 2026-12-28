#pragma once

#include "QmlUITestBase.h"

/// The head-up display names the unit that its numbers are in, whatever the units of the settings
class HudUnitsUITest : public QmlUITestBase
{
    Q_OBJECT

private slots:
    void _unitsOfTheSettings_data();
    void _unitsOfTheSettings();
};
