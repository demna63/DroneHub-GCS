import QtQuick

import QGroundControl

/// Parameters of a generated setup page (tools/generators/config_qml): the Fact for a row, and a view
/// whose value is the staged one and whose assignment stages a change instead of writing it.
QtObject {
    /// FactPanelController of the page
    required property var panel
    readonly property var _stage: QGroundControl.corePlugin.stagedParameters
    /// While a switch goes off: {parameter: raw value} of what it changes, as the user has chosen it and not as Claude suggests
    property var _taken: null

    /// What the getters of view() read now. A plain object: nothing may be bound to it
    readonly property var _reads: ({ vehicle: false })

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
            get value()     { void(stage.revision); void(source.value); return Number(_reads.vehicle ? stage.vehicleValue(source) : stage.value(source)) },
            set value(v)    { _take(name, source); stage.set(source, v) },
            get rawValue()  { void(stage.revision); void(source.value); return Number(_reads.vehicle ? stage.vehicleRawValue(source) : stage.rawValue(source)) },
            set rawValue(v) { _take(name, source); stage.setRaw(source, v) }
        }
    }

    /// Whether an expression of the page about its views is another one with the values of the vehicle: then what a switch shows is
    /// not written yet. Another action for a failsafe that stays on does not change its switch
    function differs(expression) {
        const wanted = expression()
        _reads.vehicle = true
        try {
            return expression() !== wanted
        } finally {
            _reads.vehicle = false
        }
    }

    function _take(name, source) {
        if (_taken !== null && _taken[name] === undefined) {
            _taken[name] = Number(_stage.ownRawValue(source))
        }
    }

    /// A switch whose page says what on and off mean. `off` is the action in words, too: it names the switch, since several can
    /// change one parameter. On again gives back what off has taken, and the action of the page is only for the first time, or when
    /// the switch would not be on with that (isOn): one of two switches of a parameter was taken from a suggestion of Claude
    function toggle(name, checked, isOn, on, off) {
        if (!checked) {
            _taken = {}
            off()
            const taken = _taken
            _taken = null
            for (const parameter in taken) {
                // It was off before, and only a suggestion of Claude is refused: what the user had on stays remembered
                if (taken[parameter] === Number(_stage.rawValue(fact(parameter)))) {
                    return
                }
            }
            _stage.rememberSwitchedOff(name, taken)
            return
        }
        on()
        const before = _stage.switchedOff(name)
        for (const parameter in before) {
            const source = fact(parameter)
            if (source) {
                _stage.setRaw(source, before[parameter])
            }
        }
        if (!isOn()) {
            on()
        }
    }
}
