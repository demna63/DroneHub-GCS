import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// One vehicle parameter on a setup page whose changes are staged (StagedParameters): name, parameter
/// id and description on the left, the control on the right. While a change waits, a chip shows the
/// value the vehicle still has; a click drops the change.
GridLayout {
    id:             root
    columns:        width < 430 * _k && _controlWidth > 80 * _k ? 1 : 2
    columnSpacing:  Math.round(16 * _k)
    rowSpacing:     columns === 1 ? Math.round(8 * _k) : 0
    visible:        fact !== null

    default property alias controls:    controlSlot.data

    property string label
    property string description
    property var    fact:               null
    /// Second row of the same parameter: no parameter id and no chip
    property bool   secondary:          false
    /// What the vehicle reports now, next to the name: the switch position in use, a switch that is on
    property string badge
    /// The choice leaves the vehicle without protection: the description is a warning
    property bool   caution:            false
    /// The row begins a group: its name is the heading of the rows below
    property bool   heading:            false
    /// Hairline above the row, for a list of rows of the same kind
    property bool   divider:            false
    /// Why the last typed value was refused
    property string error
    readonly property var  stage:       QGroundControl.corePlugin.stagedParameters
    readonly property bool staged:      { void(stage.revision); return fact ? stage.contains(fact) : false }
    /// Staged value, or the vehicle's
    readonly property var  value:       { void(stage.revision); return fact ? (void(fact.value), stage.value(fact)) : undefined }
    /// What the vehicle has confirmed, also while and after a write that it does not answer
    readonly property var  vehicleValue: { void(stage.revision); return fact ? (void(fact.value), stage.vehicleValue(fact)) : undefined }

    readonly property real _k:          ScreenTools.defaultFontPixelHeight / 16
    readonly property real _controlWidth: controlSlot.implicitWidth

    Rectangle {
        Layout.fillWidth:       true
        Layout.columnSpan:      root.columns
        Layout.preferredHeight: 1
        visible:                root.divider
        color:                  Theme.rowDivider
    }

    ColumnLayout {
        Layout.fillWidth:       true
        Layout.preferredWidth:  1   // the texts wrap; they must not widen the page
        Layout.minimumWidth:    Math.round(110 * root._k)
        Layout.topMargin:       Math.round(9 * root._k)
        Layout.bottomMargin:    Math.round(9 * root._k)
        spacing:                Math.round(2 * root._k)

        Flow {
            Layout.fillWidth:   true
            spacing:            Math.round(10 * root._k)

            Text {
                id:             nameText
                width:          Math.min(implicitWidth, parent.width)
                wrapMode:       Text.WordWrap
                text:           root.label
                color:          Theme.textPrimary
                font.family:    Theme.fontFamilyUi
                font.pixelSize: Math.round((root.heading ? 17 : 15) * root._k)
                font.weight:    root.heading || root.badge !== "" ? Font.DemiBold : Font.Medium
            }
            Text {
                height:             nameText.height / nameText.lineCount
                verticalAlignment:  Text.AlignVCenter
                visible:            text !== "" && !root.secondary
                text:               root.fact ? root.fact.name : ""
                color:              Theme.textOnGlassQuiet
                font.family:        Theme.fontFamilyUi
                font.pixelSize:     Math.round(12.5 * root._k)
            }
            Row {
                id:             nowMark
                height:         nameText.height / nameText.lineCount
                visible:        root.badge !== ""
                spacing:        Math.round(7 * root._k)
                Dart {
                    anchors.verticalCenter: parent.verticalCenter
                    height:                 Math.round(12 * root._k)
                    // It flies in, so the eye finds the line when the switch is flipped
                    transform: Translate { id: flight }
                    NumberAnimation {
                        target:     flight
                        property:   "x"
                        running:    nowMark.visible
                        from:       -Math.round(10 * root._k)
                        to:         0
                        duration:   Theme.motionHover
                        easing.type: Easing.OutCubic
                    }
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text:                   root.badge
                    color:                  Theme.textPrimary
                    font.family:            Theme.fontFamilyUi
                    font.pixelSize:         Math.round(13 * root._k)
                }
            }
            ParamNowChip {
                height:         nameText.height / nameText.lineCount
                fact:           root.fact
                visible:        root.staged && !root.secondary
                onDropped:      root.error = ""
            }
        }
        Text {
            Layout.fillWidth:   true
            text:               root.error !== "" ? root.error : root.description
            visible:            text !== ""
            color:              root.error !== "" || root.caution ? Theme.warning : Theme.textOnGlassQuiet
            font.family:        Theme.fontFamilyUi
            font.pixelSize:     Math.round(13 * root._k)
            wrapMode:           Text.WordWrap
        }
    }

    RowLayout {
        id:                 controlSlot
        Layout.alignment:   (root.columns === 1 ? Qt.AlignLeft : Qt.AlignRight) | Qt.AlignVCenter
        Layout.topMargin:   Math.round(7 * root._k)
        Layout.bottomMargin: Layout.topMargin
        spacing:            Math.round(10 * root._k)
    }
}
