import QtQuick
import QtQuick.Controls

import QGroundControl
import QGroundControl.Controls

/// Quiet button of the settings pages.
AbstractButton {
    id:             root
    implicitHeight: Math.round(Theme.controlHeight * _k)
    implicitWidth:  caption.implicitWidth + Math.round(34 * _k)
    hoverEnabled:   !ScreenTools.isMobile
    focusPolicy:    Qt.TabFocus
    opacity:        enabled ? 1 : 0.45

    /// For a command to a flying vehicle: held() comes after one second, clicked() has no meaning then
    property bool   needsHold:  false
    signal held()

    readonly property real _k: ScreenTools.defaultFontPixelHeight / 16
    property real   _progress:  0
    NumberAnimation on _progress {
        running:    root.needsHold && root.pressed
        from:       0
        to:         1
        duration:   1000
        onRunningChanged: if (!running && root._progress < 1) { root._progress = 0 }
        onFinished: {
            root._progress = 0
            if (root.needsHold) {
                root.held()
            }
        }
    }

    background: Rectangle {
        radius:         Math.round(Theme.radiusControl * root._k)
        color:          root.pressed ? Theme.brandPrimary : root.hovered ? Theme.fieldHover : Theme.fieldFill
        border.width:   1
        border.color:   Theme.fieldEdge
        FocusRing { shown: root.visualFocus }
        Rectangle {
            width:      parent.width * root._progress
            height:     parent.height
            radius:     parent.radius
            visible:    root._progress > 0
            color:      Theme.holdFill
        }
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
