import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// What the log can answer after the flight. A question that lacks data names the missing groups of LOG_BITMASK; a click adds them.
ColumnLayout {
    id:         root
    spacing:    0

    property var    fact:       null
    /// { text, needs: [[bit, or this bit, ...], ...], has: known without them }
    property var    questions:  []
    property string heading
    readonly property var  _stage:      QGroundControl.corePlugin.stagedParameters
    readonly property int  _flags:      { void(_stage.revision); return fact ? (void(fact.value), Number(_stage.value(fact))) : 0 }
    readonly property int  _before:     { void(_stage.revision); return fact ? (void(fact.value), Number(_stage.vehicleValue(fact))) : 0 }
    readonly property real _k:          ScreenTools.defaultFontPixelHeight / 16

    function _missing(question, flags) {
        return question.has ? [] : question.needs.filter(bits => !bits.some(bit => (flags & (1 << bit)) !== 0)).map(bits => bits[0])
    }
    function _name(bit) {
        const index = Array.from(fact.bitmaskValues).findIndex(value => Number(value) === (1 << bit))
        return index < 0 ? String(bit) : fact.bitmaskStrings[index]
    }

    Text {
        Layout.fillWidth:       true
        Layout.topMargin:       Math.round(8 * root._k)
        Layout.bottomMargin:    Math.round(4 * root._k)
        text:                   root.heading
        wrapMode:               Text.WordWrap
        color:                  Theme.textPrimary
        font.family:            Theme.fontFamilyUi
        font.pixelSize:         Math.round(15 * root._k)
        font.weight:            Font.Medium
    }
    Repeater {
        model: root.questions
        Flow {
            id: row
            required property var modelData
            readonly property var  missing:     root._missing(modelData, root._flags)
            readonly property bool answered:    missing.length === 0
            readonly property bool changed:     answered !== (root._missing(modelData, root._before).length === 0)

            Layout.fillWidth:       true
            Layout.preferredWidth:  1
            spacing:                Math.round(10 * root._k)

            Row {
                height:     Math.round(38 * root._k)
                spacing:    Math.round(10 * root._k)
                Item {
                    width:  Math.round(14 * root._k)
                    height: parent.height
                    QGCColoredImage {
                        anchors.centerIn:   parent
                        visible:            row.answered
                        width:              parent.width
                        height:             width
                        sourceSize.height:  height
                        source:             "/InstrumentValueIcons/checkmark.svg"
                        color:              row.changed ? Theme.telemetryAccent : Theme.textPrimary
                    }
                    Rectangle {
                        anchors.centerIn:   parent
                        visible:            !row.answered
                        width:              Math.round(10 * root._k)
                        height:             Math.max(1, Math.round(1.5 * root._k))
                        color:              Theme.textOnGlassQuiet
                    }
                }
                Text {
                    height:             parent.height
                    verticalAlignment:  Text.AlignVCenter
                    text:               row.modelData.text
                    color:              row.answered ? Theme.textPrimary : Theme.textOnGlass
                    font.family:        Theme.fontFamilyUi
                    font.pixelSize:     Math.round(15 * root._k)
                }
            }
            ParamChip {
                visible:    !row.answered
                enabled:    !root._stage.writing
                text:       qsTr("Add: %1").arg(row.missing.map(root._name).join(", "))
                onClicked:  root._stage.set(root.fact, row.missing.reduce((flags, bit) => flags | (1 << bit), root._flags))
            }
        }
    }
}
