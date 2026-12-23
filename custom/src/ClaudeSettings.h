#pragma once

#include "SettingsGroup.h"

/// Connection to Claude (Application Settings > Claude).
class ClaudeSettings : public SettingsGroup
{
    Q_OBJECT
public:
    explicit ClaudeSettings(QObject *parent = nullptr);
    DEFINE_SETTING_NAME_GROUP()

    DEFINE_SETTINGFACT(enabled)
};
