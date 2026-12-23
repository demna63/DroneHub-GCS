#include "ClaudeSettings.h"

#include <QtQml/QQmlEngine>

DECLARE_SETTINGGROUP(Claude, "Claude")
{
    qmlRegisterUncreatableType<ClaudeSettings>("QGroundControl", 1, 0, "ClaudeSettings", "Reference only");
}

DECLARE_SETTINGSFACT(ClaudeSettings, enabled)
