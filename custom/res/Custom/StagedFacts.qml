import QtQuick

import QGroundControl

/// Parameters of a generated setup page (tools/generators/config_qml): the Fact for a row, and a view
/// whose value is the staged one and whose assignment stages a change instead of writing it.
QtObject {
    /// FactPanelController of the page
    required property var panel
    readonly property var _stage: QGroundControl.corePlugin.stagedParameters

    /// The parameter, or null when this vehicle does not have it
    function fact(name) {
        return panel.parameterExists(-1, name) ? panel.getParameterFact(-1, name, false) : null
    }

    /// Reads like a Fact in the expressions of a page. The getters keep bindings up to date.
    function view(name) {
        const source = fact(name)
        if (!source) {
            return null
        }
        const stage = _stage
        return {
            get value()     { void(stage.revision); void(source.value); return Number(stage.value(source)) },
            set value(v)    { stage.set(source, v) },
            get rawValue()  { void(stage.revision); void(source.value); return Number(stage.rawValue(source)) },
            set rawValue(v) { stage.setRaw(source, v) }
        }
    }
}
