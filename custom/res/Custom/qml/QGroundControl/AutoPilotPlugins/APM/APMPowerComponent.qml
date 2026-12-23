import QtQuick

import QGroundControl
import QGroundControl.Controls
import QGroundControl.AutoPilotPlugins.APM
import QGroundControl.AutoPilotPlugins.Common

import Custom

/// ArduPilot Power page. Upstream generates this file from VehicleConfig/APMPower.VehicleConfig.json.
SetupPage {
    id:             configPage
    pageComponent:  pageComponent

    /// Theme.inSettingsPage(): controls take the size of the settings pages
    readonly property bool flatSettingsGroups: true

    Component {
        id: pageComponent

        Item {
            width:  availableWidth
            height: powerPage.implicitHeight + stagedBar.height + ScreenTools.defaultFontPixelHeight * 3

            property alias sectionIdFilter: powerPage.sectionIdFilter

            PowerModulePresetController { id: presetController }

            PowerPage {
                id:         powerPage
                width:      Math.min(parent.width - ScreenTools.defaultFontPixelWidth, ScreenTools.defaultFontPixelHeight * 58)
                controller: presetController
            }
        }
    }

    StagedBar {
        id:             stagedBar
        z:              1
        anchors.left:   parent.left
        anchors.right:  parent.right
        anchors.bottom: parent.bottom
    }
}
