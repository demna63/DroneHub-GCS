import QtQuick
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
            ParamChip {
                required property int    index
                required property string modelData
                readonly property int  bit: Number(root.fact.bitmaskValues[index])

                text:       modelData
                on:         (root._flags & bit) !== 0
                changed:    header.staged && ((Number(header.vehicleValue) ^ root._flags) & bit) !== 0
                enabled:    !header.stage.writing && (!root._all || index === 0)
                onClicked: {
                    const flags = root.firstEntryIsAll && index === 0 && !on ? bit : on ? root._flags & ~bit : root._flags | bit
                    header.error = header.stage.set(root.fact, flags)
                }
            }
        }
    }
}
