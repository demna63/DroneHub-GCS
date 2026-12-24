import QtQuick

import Custom

/// RC switch that starts AutoTune (RCn_OPTION = 17). Staged like the rest of the page.
ParamAssign {
    required property var controller

    panel:          controller
    label:          qsTr("Channel for AutoTune switch:").replace(/:$/, "")
    paramTemplate:  "RC#_OPTION"
    functionValue:  17
    firstChannel:   7
    lastChannel:    12
}
