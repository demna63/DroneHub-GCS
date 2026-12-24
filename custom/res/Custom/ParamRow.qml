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
    rowSpacing:     Math.round(8 * _k)
    visible:        fact !== null

    default property alias controls:    controlSlot.data

    property string label
    property string description
    property var    fact:               null
    /// Second row of the same parameter: no parameter id and no chip
    property bool   secondary:          false
    /// Short state next to the name, such as the switch position in use now
    property string badge
    /// Why the last typed value was refused
    property string error
    readonly property var  stage:       QGroundControl.corePlugin.stagedParameters
    readonly property bool staged:      { void(stage.revision); return fact ? stage.contains(fact) : false }
    /// Staged value, or the vehicle's
    readonly property var  value:       { void(stage.revision); return fact ? (void(fact.value), stage.value(fact)) : undefined }

    readonly property real _k:          ScreenTools.defaultFontPixelHeight / 16
    readonly property real _controlWidth: controlSlot.implicitWidth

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
                text:           root.label
                color:          Theme.textPrimary
                font.family:    Theme.fontFamilyUi
                font.pixelSize: Math.round(15 * root._k)
                font.weight:    Font.Medium
            }
            Text {
                height:             nameText.height
                verticalAlignment:  Text.AlignVCenter
                visible:            text !== "" && !root.secondary
                text:               root.fact ? root.fact.name : ""
                color:              Theme.textOnGlassQuiet
                font.family:        Theme.fontFamilyUi
                font.pixelSize:     Math.round(12.5 * root._k)
            }
            Rectangle {
                height:         nameText.height
                width:          badgeText.implicitWidth + Math.round(16 * root._k)
                visible:        root.badge !== ""
                radius:         Math.round(8 * root._k)
                color:          Theme.brandPrimary
                Text {
                    id:                 badgeText
                    anchors.centerIn:   parent
                    text:               root.badge
                    color:              Theme.textPrimary
                    font.family:        Theme.fontFamilyUi
                    font.pixelSize:     Math.round(12.5 * root._k)
                    font.weight:        Font.Medium
                }
            }
            Rectangle {
                height:         nameText.height
                width:          chipRow.implicitWidth + Math.round(16 * root._k)
                visible:        root.staged && !root.secondary
                radius:         Math.round(8 * root._k)
                color:          chipMouse.containsMouse ? "#3858D8CE" : "#2458D8CE"

                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Drop this change")

                Row {
                    id:                 chipRow
                    anchors.centerIn:   parent
                    spacing:            Math.round(5 * root._k)

                    QGCColoredImage {
                        anchors.verticalCenter: parent.verticalCenter
                        width:                  Math.round(13 * root._k)
                        height:                 width
                        sourceSize.height:      height
                        source:                 "/InstrumentValueIcons/reload.svg"
                        color:                  Theme.telemetryAccent
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        width:                  Math.min(implicitWidth, Math.round(190 * root._k))
                        elide:                  Text.ElideRight
                        text: {
                            void(root.stage.revision)
                            const change = root.fact ? root.stage.changes.find(entry => entry.name === root.fact.name) : undefined
                            return change ? qsTr("now %1").arg(change.from) : ""
                        }
                        color:                  Theme.telemetryAccent
                        font.family:            Theme.fontFamilyUi
                        font.pixelSize:         Math.round(12.5 * root._k)
                        font.weight:            Font.Medium
                    }
                }
                MouseArea {
                    id:                 chipMouse
                    anchors.fill:       parent
                    anchors.margins:    -Math.round(8 * root._k)
                    hoverEnabled:       !ScreenTools.isMobile
                    cursorShape:        Qt.PointingHandCursor
                    onClicked: {
                        root.error = ""
                        root.stage.discard(root.fact)
                    }
                }
            }
        }
        Text {
            Layout.fillWidth:   true
            text:               root.error !== "" ? root.error : root.description
            visible:            text !== ""
            color:              root.error !== "" ? Theme.warning : Theme.textOnGlassQuiet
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
