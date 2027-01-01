import QtQuick
import QtQuick.Controls

import QGroundControl
import QGroundControl.Controls

/// Small on/off button with a name: a flag of a parameter. It shows `on`; a click only asks for a change.
AbstractButton {
    id:             chip
    property bool on:       false
    property bool changed:  false   ///< waits to be written
    readonly property real _k: ScreenTools.defaultFontPixelHeight / 16

    opacity:        enabled ? 1 : 0.5
    implicitHeight: Math.round(36 * _k)
    implicitWidth:  chipRow.implicitWidth + Math.round(24 * _k)
    hoverEnabled:   !ScreenTools.isMobile
    focusPolicy:    Qt.TabFocus
    Accessible.role:    Accessible.CheckBox
    Accessible.name:    text
    Accessible.checked: on

    background: Rectangle {
        radius:         Math.round(Theme.radiusMd * chip._k)
        color:          chip.on ? Theme.selectedFill : chip.hovered ? Theme.fieldHover : "transparent"
        border.width:   1
        border.color:   chip.changed ? Theme.telemetryAccent : chip.on ? Theme.fieldEdge : Theme.switchOffEdge
        FocusRing { shown: chip.visualFocus }
    }
    contentItem: Item {
        Row {
            id:                 chipRow
            anchors.centerIn:   parent
            spacing:            Math.round(7 * chip._k)
            QGCColoredImage {
                anchors.verticalCenter: parent.verticalCenter
                visible:                chip.on
                width:                  Math.round(13 * chip._k)
                height:                 width
                sourceSize.height:      height
                source:                 "/InstrumentValueIcons/checkmark.svg"
                color:                  chip.changed ? Theme.telemetryAccent : Theme.textPrimary
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text:                   chip.text
                color:                  chip.on ? Theme.textPrimary : Theme.textOnGlass
                font.family:            Theme.fontFamilyUi
                font.pixelSize:         Math.round(14 * chip._k)
                font.weight:            Font.Medium
            }
        }
    }
}
