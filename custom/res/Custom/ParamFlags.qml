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
    /// Only these flags, with the names of the page: [{ text, bit }]. The parameter has others, so its own chip stays away
    property var    entries:            []
    readonly property var  _entries:    entries.length > 0 || !fact ? entries
                                            : Array.from(fact.bitmaskStrings, (text, index) => ({ text: text, bit: Number(fact.bitmaskValues[index]) }))
    readonly property int  _flags:      header.value === undefined ? 0 : Number(header.value)
    readonly property bool _all:        firstEntryIsAll && !!fact && (_flags & fact.bitmaskValues[0]) !== 0
    readonly property real _k:          ScreenTools.defaultFontPixelHeight / 16

    ParamRow {
        id:                 header
        Layout.fillWidth:   true
        secondary:          root.entries.length > 0
    }
    Flow {
        Layout.fillWidth:       true
        Layout.preferredWidth:  1
        Layout.bottomMargin:    Math.round(10 * root._k)
        spacing:                Math.round(8 * root._k)

        Repeater {
            model: root._entries
            ParamChip {
                required property int    index
                required property var    modelData
                readonly property int  bit: modelData.bit

                text:       modelData.text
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
