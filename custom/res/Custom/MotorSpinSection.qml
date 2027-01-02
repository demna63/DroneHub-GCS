import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// How fast the motors turn when armed and at least in the air (*_SPIN_ARM, *_SPIN_MIN): one scale with both,
/// and their numbers.
ParamSection {
    id:         spin
    visible:    _spinHandles.length > 0 || spinArm.visible || spinMin.visible || spinMax.visible
    heading:    qsTranslate("MotorComponent", "Motors")

    /// StagedFacts of the page
    required property var facts
    /// "MOT_" or "Q_M_"
    property string prefix:     "MOT_"
    property bool   showMax:    true

    readonly property string _armText: qsTranslate("APMESCComponent", "Spin when armed")
    readonly property string _lowText: qsTranslate("APMESCComponent", "Spin minimum")
    // Constant while the user drags: depends on the vehicle only
    readonly property var  _spinHandles: {
        const arm = facts.fact(prefix + "SPIN_ARM"), low = facts.fact(prefix + "SPIN_MIN")
        return arm && low ? [{ fact: arm, label: _armText, factor: 100, step: 0.01, zone: Theme.meterTrack },
                             { fact: low, label: _lowText, factor: 100, step: 0.01, zone: Theme.holdFill }] : []
    }
    readonly property var  _arm:    facts.view(prefix + "SPIN_ARM")
    readonly property var  _low:    facts.view(prefix + "SPIN_MIN")
    readonly property var  _shares: _arm && _low ? [_arm.value * 100, _low.value * 100] : []

    ThresholdScale {
        Layout.fillWidth:   true
        Layout.topMargin:   Math.round(ScreenTools.defaultFontPixelHeight * 0.4)
        Layout.bottomMargin: Layout.topMargin
        visible:            handles.length > 0
        handles:            spin._spinHandles
        from:               0
        // A handle cannot be dragged above 30 %, so the scale does not move below it
        to:                 Math.max(30, ...spin._shares.map(share => Math.ceil(share / 10 - 1e-6) * 10))
        unit:               "%"
        // A share between two whole numbers shows its tenth
        decimals:           spin._shares.some(share => Math.abs(share - Math.round(share)) > 1e-3) ? 1 : 0
        topZone:            Theme.scaleFillStrong
    }
    ParamNote {
        warning:    true
        visible:    text !== ""
        text:       spin._arm && spin._low && spin._arm.value >= spin._low.value
                    ? qsTranslate("PowerPage", "\"%1\" must be lower than \"%2\"").arg(spin._armText).arg(spin._lowText) : ""
    }
    ParamNote {
        warning:    true
        visible:    !!spin._arm && spin._arm.value <= 0
        text:       qsTranslate("APMESCComponent", "At 0 the propellers stand still on an armed vehicle, and it looks safe")
    }
    ParamNumber { id: spinArm; Layout.fillWidth: true; label: spin._armText; fact: spin.facts.fact(spin.prefix + "SPIN_ARM") }
    ParamNumber { id: spinMin; Layout.fillWidth: true; divider: true; label: spin._lowText; fact: spin.facts.fact(spin.prefix + "SPIN_MIN") }
    ParamNumber {
        id:                 spinMax
        Layout.fillWidth:   true
        divider:            true
        label:              qsTranslate("APMESCComponent", "Spin maximum")
        fact:               spin.showMax ? spin.facts.fact(spin.prefix + "SPIN_MAX") : null
    }
}
