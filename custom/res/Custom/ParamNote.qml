import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// Line of text between the parameter rows of a setup page.
Text {
    property bool warning: false
    readonly property real _k: ScreenTools.defaultFontPixelHeight / 16

    Layout.fillWidth:       true
    Layout.preferredWidth:  1
    Layout.topMargin:       Math.round(6 * _k)
    Layout.bottomMargin:    Math.round(6 * _k)
    color:                  warning ? Theme.warning : Theme.textOnGlass
    wrapMode:               Text.WordWrap
    font.family:            Theme.fontFamilyUi
    font.pixelSize:         Math.round(14 * _k)
}
