import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// Titled group of parameter rows on a setup page.
ColumnLayout {
    id:         section
    spacing:    0

    property string heading
    readonly property real _k: ScreenTools.defaultFontPixelHeight / 16

    Text {
        Layout.fillWidth:       true
        Layout.topMargin:       Math.round(22 * section._k)
        Layout.bottomMargin:    Math.round(4 * section._k)
        visible:                text !== ""
        text:                   section.heading
        color:                  Theme.textPrimary
        font.family:            Theme.fontFamilyUi
        font.pixelSize:         Math.round(17 * section._k)
        font.weight:            Font.DemiBold
        wrapMode:               Text.WordWrap
    }
}
