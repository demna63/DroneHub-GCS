import QtQuick

import QGroundControl
import QGroundControl.Controls

/// Heading of a failsafe whose parameter says whether it is on and what it does: 0 is off. Switched off and on again it gets back
/// the action that it had (StagedFacts.toggle).
ParamSwitch {
    id: root

    required property var       facts   ///< StagedFacts of the page
    required property string    param
    /// What it does when it is switched on for the first time
    property int    firstAction:    1
    /// What starts it, and what it means that it is off
    property string onText
    property string offText
    readonly property var _view:    facts.view(param)

    function _isOn() { return !!_view && _view.rawValue !== 0 }

    heading:        true
    custom:         true
    fact:           facts.fact(param)
    checked:        _isOn()
    changed:        facts.differs(_isOn)
    description:    checked ? onText : offText
    caution:        !checked
    onToggled:      (checked) => facts.toggle(param + " = 0", checked, _isOn, () => { _view.rawValue = firstAction }, () => { _view.rawValue = 0 })
}
