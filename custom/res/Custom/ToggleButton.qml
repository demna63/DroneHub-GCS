import QtQuick
import QtQuick.Controls

import QGroundControl
import QGroundControl.Controls

/// The on/off control of the settings and setup pages. It shows `on`; a click only asks for a change.
AbstractButton {
    id:                 toggle
    property bool on:   false
    readonly property real _k: ScreenTools.defaultFontPixelHeight / 16

    implicitWidth:      Math.round(52 * _k)
    implicitHeight:     Math.round(Theme.controlHeight * _k)
    focusPolicy:        Qt.TabFocus
    hoverEnabled:       !ScreenTools.isMobile
    opacity:            enabled ? 1 : 0.45
    Accessible.role:    Accessible.CheckBox
    Accessible.checked: on

    contentItem: Item {
        Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            width:                  parent.width
            height:                 Math.round(30 * toggle._k)
            radius:                 height / 2
            color:                  toggle.on ? Theme.brandPrimary : toggle.hovered ? Theme.selectedFill : Theme.navSelectedFill
            border.width:           1
            border.color:           toggle.visualFocus || toggle.on ? Theme.telemetryAccent : Theme.fieldEdge
            Behavior on color       { ColorAnimation { duration: 120 } }

            Rectangle {
                x:                  toggle.on ? parent.width - width - y : y
                y:                  Math.round(4 * toggle._k)
                width:              parent.height - y * 2
                height:             width
                radius:             width / 2
                color:              Theme.textPrimary
                Behavior on x       { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
            }
        }
    }
}
