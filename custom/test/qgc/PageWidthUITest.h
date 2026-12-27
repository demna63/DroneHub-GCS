#pragma once

#include "QmlUITestBase.h"

/// No settings page may need sideways scrolling, in the smallest window the app allows
class PageWidthUITest : public QmlUITestBase
{
    Q_OBJECT

private slots:
    void _settingsPagesFit_data();
    void _settingsPagesFit();
};
