import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// Flags of a staged parameter as chips.
ColumnLayout {
    id:         root
    spacing:    0
    visible:    !!fact

    property alias  label:              header.label
    property alias  description:        header.description
    property alias  fact:               header.fact
    /// The first flag means all of them; the others have no effect while it is on
    property bool   firstEntryIsAll:    false
    readonly property int  _flags:      header.value === undefined ? 0 : Number(header.value)
    readonly property bool _all:        firstEntryIsAll && !!fact && (_flags & fact.bitmaskValues[0]) !== 0
    readonly property real _k:          ScreenTools.defaultFontPixelHeight / 16

    ParamRow {
        id:                 header
        Layout.fillWidth:   true
    }
    Flow {
        Layout.fillWidth:       true
        Layout.preferredWidth:  1
        Layout.bottomMargin:    Math.round(10 * root._k)
        spacing:                Math.round(8 * root._k)

        Repeater {
            model: root.fact ? root.fact.bitmaskStrings : []
            AbstractButton {
                id:             chip
                required property int    index
                required property string modelData
                readonly property int  bit: Number(root.fact.bitmaskValues[index])
                readonly property bool on:  (root._flags & bit) !== 0

                enabled:        !header.stage.writing && (!root._all || index === 0)
                opacity:        enabled ? 1 : 0.5
                implicitHeight: Math.round(36 * root._k)
                implicitWidth:  chipRow.implicitWidth + Math.round(24 * root._k)
                hoverEnabled:   !ScreenTools.isMobile
                focusPolicy:    Qt.TabFocus
                Accessible.role:    Accessible.CheckBox
                Accessible.name:    modelData
                Accessible.checked: on
                onClicked: {
                    const flags = root.firstEntryIsAll && index === 0 && !on ? bit : on ? root._flags & ~bit : root._flags | bit
                    header.error = header.stage.set(root.fact, flags)
                }

                background: Rectangle {
                    radius:         Math.round(12 * root._k)
                    color:          chip.on ? "#3858D8CE" : chip.hovered ? Theme.fieldHover : Theme.fieldFill
                    border.width:   1
                    border.color:   chip.visualFocus || chip.on ? Theme.telemetryAccent : Theme.fieldEdge
                }
                contentItem: Item {
                    Row {
                        id:                 chipRow
                        anchors.centerIn:   parent
                        spacing:            Math.round(7 * root._k)
                        QGCColoredImage {
                            anchors.verticalCenter: parent.verticalCenter
                            visible:                chip.on
                            width:                  Math.round(13 * root._k)
                            height:                 width
                            sourceSize.height:      height
                            source:                 "/InstrumentValueIcons/checkmark.svg"
                            color:                  Theme.telemetryAccent
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text:                   chip.modelData
                            color:                  Theme.textPrimary
                            font.family:            Theme.fontFamilyUi
                            font.pixelSize:         Math.round(14 * root._k)
                        }
                    }
                }
            }
        }
    }
}
