import QtQuick

import QGroundControl
import QGroundControl.Controls

/// Typed number of a staged parameter.
ParamRow {
    id: root

    /// The user typed a number and it was accepted
    signal accepted(real value)

    function focusInput() { input.forceActiveFocus() }

    function _refresh() {
        if (!input.activeFocus || !input._edited) {
            input.text = value === undefined ? "" : stage.numberText(fact, value)
        }
    }
    onValueChanged: {
        error = ""
        _refresh()
    }
    onFactChanged: {
        error = ""
        input._edited = false
        _refresh()
    }

    ParamNumberInput {
        id:         input
        units:      root.fact ? root.fact.units : ""
        enabled:    !root.stage.writing
        invalid:    root.error !== ""
        changed:    root.staged
        accept:     (text) => {
            const refused = root.stage.set(root.fact, text)
            root._refresh()
            root.error = refused
            if (refused === "") {
                root.accepted(Number(text))
            }
            return refused === ""
        }
        Component.onCompleted:  root._refresh()
        Accessible.name:        root.label
    }
}
