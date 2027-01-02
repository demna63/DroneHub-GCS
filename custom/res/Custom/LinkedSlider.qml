import QtQuick

import QGroundControl

/// Slider that sets other parameters with it: the gains of pitch with those of roll. It says which ones, and in
/// amber when the vehicle has other values in them (after AutoTune, for one), because a move replaces those.
ParamSlider {
    id: root

    /// StagedFacts of the page
    required property var facts
    required property string param
    /// [{ name, factor }]: value = value of the slider × factor
    property var linked: []

    readonly property var  _stage:  QGroundControl.corePlugin.stagedParameters
    readonly property var  _others: linked.filter(entry => facts.fact(entry.name))
    readonly property bool _same: {
        void(_stage.revision)
        const has = fact => (void(fact.value), Number(_stage.vehicleValue(fact)))
        return !fact || _others.every(entry => {
            const want = has(fact) * entry.factor
            return Math.abs(has(facts.fact(entry.name)) - want) <= Math.abs(want) * 0.01 + 1e-6
        })
    }

    fact:           facts.fact(param)
    caution:        !_same
    description:    _others.length === 0 ? ""
                    : (_same ? qsTr("Sets these too: %1")
                             : qsTr("These have their own values now, and a change here replaces them: %1")).arg(_others.map(entry => entry.name).join(", "))
    onChosen: (value) => {
        for (const entry of _others) {
            facts.view(entry.name).rawValue = value * entry.factor
        }
    }
}
