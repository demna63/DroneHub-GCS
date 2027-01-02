import QtQuick

import QGroundControl
import QGroundControl.Controls

/// Staged number with its name above it, and the value the vehicle still has below it. For groups of numbers side by side.
Column {
    id: root

    property string label
    property var    fact:   null
    property string units
    readonly property real _k: ScreenTools.defaultFontPixelHeight / 16

    spacing:    Math.round(4 * _k)
    visible:    fact !== null

    Text {
        width:          parent.width
        height:         Math.round(18 * root._k)     // the same for Georgian and Latin letters
        elide:          Text.ElideRight
        text:           root.label
        color:          Theme.textOnGlass
        font.family:    Theme.fontFamilyUi
        font.pixelSize: Math.round(13 * root._k)
    }
    ParamCell {
        width:              parent.width
        fact:               root.fact
        units:              root.units
        Accessible.name:    root.fact ? root.fact.name : ""
    }
    ParamNowChip {
        fact:               root.fact
        maximumTextWidth:   root.width - Math.round(34 * root._k)
    }
}
