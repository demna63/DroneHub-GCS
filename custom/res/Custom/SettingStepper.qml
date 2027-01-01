import QtQuick
import QtQuick.Layouts
import QtQuick.Controls

import QGroundControl
import QGroundControl.Controls

/// Number changed in steps, clamped to the fact's range.
SettingRow {
    id: root

    property real step: 5

    component StepButton: AbstractButton {
        id:             stepButton
        width:          Math.round(42 * root._k)
        height:         Math.round(Theme.controlHeight * root._k)
        focusPolicy:    Qt.TabFocus
        hoverEnabled:   !ScreenTools.isMobile
        opacity:        enabled ? 1 : 0.35
        autoRepeat:     true

        property string iconSource

        background: Rectangle {
            radius:         Math.round(Theme.radiusControl * root._k)
            color:          stepButton.pressed ? Theme.brandPrimary : stepButton.hovered ? Theme.fieldEdge : "transparent"
            border.width:   stepButton.visualFocus ? 1 : 0
            border.color:   Theme.telemetryAccent
        }
        contentItem: Item {
            QGCColoredImage {
                anchors.centerIn:   parent
                width:              Math.round(16 * root._k)
                height:             width
                sourceSize.height:  height
                source:             stepButton.iconSource
                color:              Theme.textPrimary
            }
        }
    }

    Rectangle {
        Layout.preferredWidth:  Math.round(158 * root._k)
        Layout.preferredHeight: Math.round(Theme.controlHeight * root._k)
        radius:                 Math.round(Theme.radiusControl * root._k)
        color:                  Theme.fieldFill
        border.width:           1
        border.color:           Theme.fieldEdge

        StepButton {
            anchors.left:   parent.left
            iconSource:     "/InstrumentValueIcons/cheveron-left.svg"
            enabled:        root.fact && root.fact.value > root.fact.min
            onClicked:      root.fact.value = Math.max(root.fact.min, root.fact.value - root.step)
            Accessible.name: qsTr("Decrease")
        }
        Text {
            anchors.centerIn:   parent
            text:               root.fact ? root.fact.valueString + (root.fact.units !== "" ? " " + root.fact.units : "") : ""
            color:              Theme.textPrimary
            font.family:        Theme.fontFamilyUi
            font.pixelSize:     Math.round(15 * root._k)
            font.weight:        Font.Medium
        }
        StepButton {
            anchors.right:  parent.right
            iconSource:     "/InstrumentValueIcons/cheveron-right.svg"
            enabled:        root.fact && root.fact.value < root.fact.max
            onClicked:      root.fact.value = Math.min(root.fact.max, root.fact.value + root.step)
            Accessible.name: qsTr("Increase")
        }
    }
}
