import QtQuick

import QGroundControl
import QGroundControl.Controls

/// Steps to do one after another, each with its number.
Column {
    id:         root
    spacing:    Math.round(10 * _k)

    property var steps: []
    readonly property real _k: ScreenTools.defaultFontPixelHeight / 16

    Repeater {
        model: root.steps
        Row {
            id: step
            required property int    index
            required property string modelData
            spacing: Math.round(12 * root._k)

            Rectangle {
                id:             disc
                width:          Math.round(24 * root._k)
                height:         width
                radius:         width / 2
                color:          Theme.fieldFill
                border.width:   1
                border.color:   Theme.fieldEdge
                Text {
                    anchors.centerIn:   parent
                    text:               step.index + 1
                    color:              Theme.textPrimary
                    font.family:        Theme.fontFamilyUi
                    font.pixelSize:     Math.round(13 * root._k)
                    font.weight:        Font.DemiBold
                }
            }
            Text {
                width:          root.width - disc.width - step.spacing
                topPadding:     Math.round(3 * root._k)
                // The numbers stand for the dashes that some texts start with
                text:           step.modelData.replace(/^[-–•]\s*/, "")
                color:          Theme.textOnGlass
                wrapMode:       Text.WordWrap
                font.family:    Theme.fontFamilyUi
                font.pixelSize: Math.round(14 * root._k)
            }
        }
    }
}
