import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// Before the engine arms a vehicle (EngineCommands): what has changed in it since the user has last seen it, and the button that agrees
/// to exactly that. Before that, when the vehicle takes long to answer, that it is being asked.
Popup {
    id:             card
    parent:         Overlay.overlay
    x:              Math.round((parent.width - width) / 2)
    y:              Math.round(ScreenTools.toolbarHeight + 12 * _k) + globals.linkWarningHeight
    width:          Math.min(Math.round(520 * _k), parent.width - Math.round(24 * _k))
    height:         Math.min(implicitHeight, parent.height - y - Math.round(8 * _k))
    padding:        Math.round(18 * _k)
    modal:          false
    focus:          false
    closePolicy:    Popup.NoAutoClose
    visible:        _waits && (!commands.checking || _long)

    readonly property var   commands:   QGroundControl.corePlugin.engineCommands
    readonly property bool  _waits:     commands ? commands.vehicleId !== 0 : false
    readonly property bool  _asks:      _waits && !commands.checking
    readonly property bool  _gone:      _asks && commands.gone.length > 0
    readonly property real  _k:         ScreenTools.defaultFontPixelHeight / 16
    property bool           _long:      false

    Timer {
        interval:   1000
        running:    card._waits && card.commands.checking
        onRunningChanged: card._long = false
        onTriggered:      card._long = true
    }

    background: Rectangle {
        radius:         Theme.toastRadius
        color:          Theme.toastFill
        border.width:   card._asks ? 2 : 1
        border.color:   card._asks ? Theme.warning : Theme.toastBorder
    }

    component Line: Text {
        Layout.fillWidth:   true
        textFormat:         Text.PlainText
        color:              Theme.textOnGlassStrong
        wrapMode:           Text.Wrap
        font.family:        Theme.fontFamilyUi
        font.pixelSize:     Math.round(14.5 * card._k)
    }

    contentItem: ColumnLayout {
        spacing: Math.round(10 * card._k)

        Line {
            text:               card._waits ? qsTr("%1: vehicle %2").arg(card.commands.title).arg(card.commands.vehicleId) : ""
            color:              Theme.textPrimary
            font.pixelSize:     Math.round(20 * card._k)
            font.weight:        Font.DemiBold
        }
        Line {
            objectName: "engineArmText"
            text: card._gone ? qsTr("Uploaded from here, and not in the vehicle any more: %1. Upload it again, or say that this is right.").arg(card.commands.gone.join(", "))
                : card._asks ? qsTr("These parameters of the vehicle have changed. It is armed only when you agree to all of them.")
                : card._waits && card.commands.parametersCount > 0
                    ? qsTr("The parameters of the vehicle are being read: %1 of %2.").arg(card.commands.parametersRead).arg(card.commands.parametersCount)
                    : qsTr("The parameters and the plan of the vehicle are being checked.")
        }
        // All of them can be reached, however many there are, and the buttons stay in sight
        ListView {
            Layout.fillWidth:       true
            Layout.fillHeight:      true
            Layout.preferredHeight: Math.min(contentHeight, Math.round(280 * card._k))
            visible:                card._asks && !card._gone
            clip:                   true
            spacing:                Math.round(4 * card._k)
            model:                  card._asks ? card.commands.toConfirm : []
            ScrollBar.vertical:     ScrollBar { policy: ScrollBar.AsNeeded }
            delegate: Text {
                required property string modelData
                width:          ListView.view.width
                text:           modelData
                textFormat:     Text.PlainText
                color:          Theme.textPrimary
                wrapMode:       Text.WrapAnywhere
                font.family:    Theme.fontFamily
                font.pixelSize: Math.round(14.5 * card._k)
            }
        }
        RowLayout {
            Layout.fillWidth:   true
            spacing:            Math.round(10 * card._k)
            Item { Layout.fillWidth: true }
            SettingButton {
                objectName: "engineArmCancel"
                text:       qsTr("Cancel")
                onClicked:  card.commands.cancel()
            }
            SettingButton {
                objectName: "engineArmOpenPlan"
                visible:    card._gone
                text:       qsTr("Open the plan")
                onClicked: {
                    card.commands.cancel()
                    mainWindow.showPlanView()
                }
            }
            SettingButton {
                objectName: "engineArmGone"
                visible:    card._gone
                text:       qsTr("This is right, continue")
                onClicked:  card.commands.confirmGone()
            }
            SettingButton {
                objectName: "engineArmConfirm"
                visible:    card._asks && !card._gone
                text:       qsTr("Agree and continue")
                onClicked:  card.commands.confirm()
            }
        }
    }
}
