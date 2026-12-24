import QtQuick

import QGroundControl

/// Staged number without a row of its own, for tables.
ParamNumberInput {
    id: root
    property var    fact:   null
    readonly property var stage: QGroundControl.corePlugin.stagedParameters
    readonly property var value: { void(stage.revision); return fact ? (void(fact.value), stage.value(fact)) : undefined }

    enabled:    !!fact && !stage.writing
    changed:    { void(stage.revision); return fact ? stage.contains(fact) : false }
    invalid:    false

    function _refresh() {
        if (!activeFocus || !_edited) {
            text = value === undefined ? "" : String(Number(Number(value).toFixed(fact.decimalPlaces)))
        }
    }
    onValueChanged:         { invalid = false; _refresh() }
    onFactChanged:          { invalid = false; _edited = false; _refresh() }
    Component.onCompleted:  _refresh()
    accept: (text) => {
        const refused = stage.set(fact, text)
        _refresh()
        invalid = refused !== ""
        return refused === ""
    }
}
