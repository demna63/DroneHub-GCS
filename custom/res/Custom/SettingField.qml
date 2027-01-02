import QtQuick

import QGroundControl
import QGroundControl.Controls
import QGroundControl.FactControls

/// FactTextField in the settings style. Its background also holds the units, so it is restyled, not replaced.
FactTextField {
    id:                 root
    color:              Theme.textPrimary
    selectionColor:     Theme.brandPrimary
    selectedTextColor:  Theme.textPrimary
    font.family:        Theme.fontFamilyUi
    font.pointSize:     ScreenTools.defaultFontPointSize * 1.28
    leftPadding:        Math.round(12 * ScreenTools.defaultFontPixelHeight / 16)
    implicitHeight:     Math.round(Theme.controlHeight * ScreenTools.defaultFontPixelHeight / 16)
    verticalAlignment:  TextInput.AlignVCenter
    opacity:            enabled ? 1 : 0.45

    FocusRing {
        shown:          root.activeFocus
        controlRadius:  Math.round(Theme.radiusControl * ScreenTools.defaultFontPixelHeight / 16)
    }

    Component.onCompleted: {
        background.radius       = Math.round(Theme.radiusControl * ScreenTools.defaultFontPixelHeight / 16)
        background.color        = Qt.binding(() => root.hovered || root.activeFocus ? Theme.fieldHover : Theme.fieldFill)
        background.border.width = 1
        background.border.color = Qt.binding(() => root.validationError ? Theme.danger : Theme.fieldEdge)
    }
}
