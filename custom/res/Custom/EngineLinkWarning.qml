import QtQuick

import QGroundControl
import QGroundControl.Controls

/// Why commands do not reach a vehicle, as the engine knows it (EngineState): under the toolbar, over every view, until it is over.
/// It asks for nothing and takes no clicks. What else opens at this place goes below it (globals.linkWarningHeight).
Rectangle {
    id:         warning
    width:      Math.min(Math.round(560 * _k), parent ? parent.width - Math.round(24 * _k) : 0)
    height:     text.implicitHeight + Math.round(20 * _k)
    radius:     Theme.toastRadius
    color:      Theme.toastDangerFill
    border.width: 2
    border.color: Theme.danger
    visible:    _texts.length > 0

    readonly property var   _state: QGroundControl.corePlugin.engineState
    readonly property var   _texts: _state ? _state.warnings : []
    readonly property real  _k:     ScreenTools.defaultFontPixelHeight / 16

    Accessible.role:    Accessible.AlertMessage
    Accessible.name:    text.text

    Text {
        id:                 text
        objectName:         "engineLinkWarningText"
        anchors.centerIn:   parent
        width:              parent.width - Math.round(32 * warning._k)
        text:               warning._texts.join("\n")
        textFormat:         Text.PlainText
        color:              Theme.textPrimary
        wrapMode:           Text.Wrap
        horizontalAlignment: Text.AlignHCenter
        font.family:        Theme.fontFamilyUi
        font.pixelSize:     Math.round(15 * warning._k)
        font.weight:        Font.DemiBold
    }
}
