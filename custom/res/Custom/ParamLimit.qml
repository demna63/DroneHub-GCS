import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// Staged number that can be turned off. The page says what off means: it binds `on` and handles toggled().
ParamRow {
    id: root

    property bool on: false
    signal toggled(bool on)

    function focusInput() { input.forceActiveFocus() }

    function _refresh() {
        if (!input.activeFocus || !input._edited) {
            input.text = value === undefined || !on ? "" : stage.numberText(fact, value)
        }
    }
    onValueChanged: {
        error = ""
        _refresh()
    }
    onOnChanged:    _refresh()
    onFactChanged: {
        error = ""
        input._edited = false
        _refresh()
    }

    ParamNumberInput {
        id:                     input
        placeholderText:        root.on ? "" : qsTr("Off")
        placeholderTextColor:   Theme.textOnGlass
        units:                  root.fact && root.on ? root.fact.units : ""
        enabled:                root.on && !root.stage.writing
        invalid:                root.error !== ""
        changed:                root.staged && root.on
        accept:                 (text) => {
            const refused = root.stage.set(root.fact, text)
            root._refresh()
            root.error = refused
            return refused === ""
        }
        Component.onCompleted:  root._refresh()
        Accessible.name:        root.label
    }
    ToggleButton {
        on:                 root.on
        // Off, newly on or another number: until it is written the vehicle does not have what the switch shows
        changed:            root.staged
        enabled:            !root.stage.writing
        onClicked:          root.toggled(!root.on)
        Accessible.name:    root.label
    }
}
