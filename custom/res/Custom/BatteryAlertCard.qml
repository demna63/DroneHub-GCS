import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// The battery of the armed vehicle runs down (BatteryWatch). Over every view, stays until the pilot answers.
/// "Return" opens the usual slide to confirm; this card itself never commands the vehicle.
Popup {
    id:             card
    parent:         Overlay.overlay
    x:              Math.round((parent.width - width) / 2)
    y:              Math.round(ScreenTools.toolbarHeight + 12 * _k) + globals.linkWarningHeight
    width:          Math.min(Math.round(500 * _k), parent.width - Math.round(24 * _k))
    height:         Math.min(implicitHeight, parent.height - y - Math.round(8 * _k))
    padding:        Math.round(18 * _k)
    modal:          false
    focus:          false
    closePolicy:    Popup.NoAutoClose
    // The slide to confirm opens at the same place
    visible:        watch.alert && !_guided.confirmDialog.visible

    readonly property var   watch:      QGroundControl.corePlugin.batteryWatch
    readonly property var   _guided:    globals.guidedControllerFlyView
    readonly property real  _k:         ScreenTools.defaultFontPixelHeight / 16

    background: Rectangle {
        radius:         Theme.toastRadius
        color:          card.watch.critical ? Theme.toastDangerFill : Theme.toastFill
        border.width:   card.watch.critical ? 2 : 1
        border.color:   card.watch.critical ? Theme.danger : Theme.warning
    }

    component Line: Text {
        Layout.fillWidth:   true
        visible:            text !== ""
        textFormat:         Text.PlainText
        color:              Theme.textOnGlassStrong
        wrapMode:           Text.Wrap
        font.family:        Theme.fontFamilyUi
        font.pixelSize:     Math.round(14.5 * card._k)
    }

    contentItem: ColumnLayout {
        spacing: Math.round(10 * card._k)

        RowLayout {
            Layout.fillWidth:   true
            spacing:            Math.round(10 * card._k)
            QGCColoredImage {
                Layout.preferredWidth:  Math.round(26 * card._k)
                Layout.preferredHeight: Layout.preferredWidth
                sourceSize.height:      height
                fillMode:               Image.PreserveAspectFit
                source:                 "/qmlimages/BatteryEMERGENCY.svg"
                color:                  card.watch.critical ? Theme.danger : Theme.warning
            }
            Line {
                text:               card.watch.title
                color:              Theme.textPrimary
                font.pixelSize:     Math.round(20 * card._k)
                font.weight:        Font.DemiBold
            }
        }
        Line { text: card.watch.failsafeOff ? qsTr("The battery failsafe of the vehicle is off: it will not return by itself.") : "" }
        Line { text: card.watch.mismatchText }

        RowLayout {
            Layout.fillWidth:   true
            spacing:            Math.round(10 * card._k)
            Item { Layout.fillWidth: true }
            SettingButton {
                text:       qsTr("Understood")
                onClicked:  card.watch.acknowledge()
            }
            SettingButton {
                text:       qsTr("Return…")
                visible:    card._guided.showRTL
                onClicked: {
                    mainWindow.showFlyView()
                    if (card._guided.showRTL) {
                        card._guided.closeAll()
                        card._guided.confirmAction(card._guided.actionRTL)
                    }
                }
            }
        }
    }
}
