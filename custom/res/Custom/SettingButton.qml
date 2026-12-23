import QtQuick
import QtQuick.Controls

import QGroundControl
import QGroundControl.Controls

/// Quiet button of the settings pages.
AbstractButton {
    id:             root
    implicitHeight: Math.round(40 * _k)
    implicitWidth:  caption.implicitWidth + Math.round(34 * _k)
    hoverEnabled:   !ScreenTools.isMobile
    focusPolicy:    Qt.TabFocus
    opacity:        enabled ? 1 : 0.45

    readonly property real _k: ScreenTools.defaultFontPixelHeight / 16

    background: Rectangle {
        radius:         Math.round(13 * root._k)
        color:          root.pressed ? Theme.brandPrimary : root.hovered ? Theme.fieldHover : Theme.fieldFill
        border.width:   1
        border.color:   root.visualFocus ? Theme.telemetryAccent : Theme.fieldEdge
    }
    contentItem: Text {
        id:                     caption
        text:                   root.text
        color:                  Theme.textPrimary
        font.family:            Theme.fontFamilyUi
        font.pixelSize:         Math.round(14.5 * root._k)
        font.weight:            Font.Medium
        horizontalAlignment:    Text.AlignHCenter
        verticalAlignment:      Text.AlignVCenter
    }
}
