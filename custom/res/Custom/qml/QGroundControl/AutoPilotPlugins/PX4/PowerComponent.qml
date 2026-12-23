import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls
import QGroundControl.AutoPilotPlugins.PX4

import Custom

/// PX4 Power page. Upstream generates this file from VehicleConfig/Power.VehicleConfig.json.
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

            // ESCCalibrationDialog looks it up by this id
            PowerComponentController { id: controller }
            readonly property var configController: controller

            PowerPage {
                id:         powerPage
                width:      Math.min(parent.width - ScreenTools.defaultFontPixelWidth, ScreenTools.defaultFontPixelHeight * 58)
                controller: configController

                Text {
                    Layout.fillWidth:   true
                    Layout.topMargin:   ScreenTools.defaultFontPixelHeight * 1.5
                    text:               qsTranslate("Power.VehicleConfig.json", "ESC PWM Calibration")
                    color:              Theme.textPrimary
                    font.family:        Theme.fontFamilyUi
                    font.pixelSize:     Math.round(ScreenTools.defaultFontPixelHeight * 1.06)
                    font.weight:        Font.DemiBold
                }
                Text {
                    Layout.fillWidth:   true
                    text:               qsTranslate("Power.VehicleConfig.json", "WARNING: Propellers must be removed from vehicle prior to performing ESC calibration.")
                    color:              Theme.warning
                    wrapMode:           Text.WordWrap
                    font.family:        Theme.fontFamilyUi
                    font.pixelSize:     Math.round(ScreenTools.defaultFontPixelHeight * 0.88)
                }
                Text {
                    Layout.fillWidth:   true
                    text:               qsTranslate("Power.VehicleConfig.json", "You must use USB connection for this operation.")
                    color:              Theme.textOnGlassQuiet
                    wrapMode:           Text.WordWrap
                    font.family:        Theme.fontFamilyUi
                    font.pixelSize:     Math.round(ScreenTools.defaultFontPixelHeight * 0.88)
                }
                SettingButton {
                    text:       qsTranslate("Power.VehicleConfig.json", "Calibrate")
                    onClicked:  escDialogFactory.open()
                }
            }

            QGCPopupDialogFactory {
                id:                 escDialogFactory
                dialogComponent:    escDialogComponent
            }
            Component {
                id: escDialogComponent
                ESCCalibrationDialog { }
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
