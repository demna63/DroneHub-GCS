import QtQuick

import QGroundControl
import QGroundControl.Controls

/// On/off of a staged parameter, or of one flag in it (bitMask). With `custom` the page decides what
/// on and off mean: it binds `checked` and handles toggled().
ParamRow {
    id: root

    property int    bitMask:    0
    property bool   custom:     false
    property bool   checked:    value === undefined ? false : bitMask !== 0 ? (value & bitMask) !== 0 : Number(value) !== 0
    signal toggled(bool checked)

    ToggleButton {
        on:                 root.checked
        // Of a bit mask only this bit; the other bits have rows of their own
        changed:            root.staged && (root.custom || root.bitMask === 0 || ((root.value ^ root.vehicleValue) & root.bitMask) !== 0)
        enabled:            !root.stage.writing
        Accessible.name:    root.label
        onClicked: {
            const wanted = !root.checked
            if (root.custom) {
                root.toggled(wanted)
            } else {
                root.error = root.stage.set(root.fact, root.bitMask === 0 ? (wanted ? 1 : 0)
                                                       : wanted ? root.value | root.bitMask : root.value & ~root.bitMask)
            }
        }
    }
}
