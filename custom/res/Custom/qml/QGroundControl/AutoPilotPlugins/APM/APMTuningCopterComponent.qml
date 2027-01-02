import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls
import QGroundControl.AutoPilotPlugins.APM

import Custom

/// ArduCopter Tuning page. Upstream generates this file from VehicleConfig/APMTuningCopter.VehicleConfig.json;
/// the section names come from there, so the sidebar and the page say the same.
StagedSetupPage {
    id:             configPage
    pageComponent:  pageComponent

    FactPanelController { id: controller }
    StagedFacts { id: stagedFacts; panel: controller }

    Component {
        id: pageComponent

        Item {
            width:  availableWidth
            height: column.implicitHeight + configPage.bottomSpace

            /// One section of the sidebar, or "" for the whole page
            property string sectionIdFilter: ""

            readonly property bool   _multiRotor:   controller.vehicle.multiRotor
            readonly property var    _panel:        controller
            readonly property string _json:         "APMTuningCopter.VehicleConfig.json"

            function sectionVisible(sectionId) { return _multiRotor }
            function _shown(sectionId) { return _multiRotor && (sectionIdFilter === "" || sectionIdFilter === sectionId) }

            ColumnLayout {
                id:         column
                spacing:    0
                width:      configPage.pageWidth

                ParamSection {
                    Layout.fillWidth:   true
                    visible:            _shown("Flight Response")
                    heading:            qsTranslate(_json, "Flight Response")

                    ResponseSketch {
                        readonly property var _stage:   QGroundControl.corePlugin.stagedParameters
                        readonly property var _gain:    stagedFacts.fact("ATC_RAT_RLL_P")
                        readonly property var _smooth:  stagedFacts.fact("ATC_INPUT_TC")
                        function _vehicle(fact) { return void(_stage.revision), void(fact.value), Number(_stage.vehicleValue(fact)) }
                        function _staged(fact)  { return void(_stage.revision), void(fact.value), Number(_stage.value(fact)) }

                        Layout.fillWidth:       true
                        Layout.bottomMargin:    ScreenTools.defaultFontPixelHeight * 0.6
                        visible:                !!_gain
                        gain:                   _gain ? _vehicle(_gain) : 1
                        stagedGain:             _gain ? _staged(_gain) : 1
                        smoothing:              _smooth ? _vehicle(_smooth) : 0.15
                        stagedSmoothing:        _smooth ? _staged(_smooth) : 0.15
                    }

                    LinkedSlider {
                        Layout.fillWidth: true
                        facts:      stagedFacts
                        param:      "ATC_RAT_RLL_P"
                        linked:     [{ name: "ATC_RAT_RLL_I", factor: 1 }, { name: "ATC_RAT_PIT_P", factor: 1 }, { name: "ATC_RAT_PIT_I", factor: 1 }]
                        label:      qsTranslate(_json, "Roll/Pitch Sensitivity")
                        lowText:    qsTr("Sluggish")
                        highText:   qsTr("Twitchy")
                        from:       0.08
                        to:         0.4
                        decimals:   3
                    }
                    ParamSlider {
                        Layout.fillWidth:   true
                        divider:            true
                        label:              qsTranslate(_json, "RC Roll/Pitch Feel")
                        fact:               stagedFacts.fact("ATC_INPUT_TC")
                        // A time constant: the smaller, the crisper
                        reversed:           true
                        lowText:            qsTr("Soft")
                        highText:           qsTr("Crisp")
                    }
                    LinkedSlider {
                        Layout.fillWidth: true
                        facts:      stagedFacts
                        divider:    true
                        param:      "PSC_D_ACC_P"
                        linked:     [{ name: "PSC_D_ACC_I", factor: 2 }]
                        label:      qsTranslate(_json, "Climb Sensitivity")
                        lowText:    qsTr("Soft")
                        highText:   qsTr("Crisp")
                        from:       0.03
                        to:         1.0
                        decimals:   3
                    }
                    MotorSpinSection {
                        Layout.fillWidth:   true
                        facts:              stagedFacts
                        showMax:            false
                    }
                }

                ParamSection {
                    Layout.fillWidth:   true
                    visible:            _shown("AutoTune")
                    heading:            qsTranslate(_json, "AutoTune")

                    ParamFlags {
                        Layout.fillWidth:   true
                        label:              qsTranslate(_json, "Axes to AutoTune")
                        fact:               stagedFacts.fact("AUTOTUNE_AXES")
                    }
                    APMAutoTuneChannelSelector {
                        Layout.fillWidth:   true
                        divider:            true
                        controller:         _panel
                    }
                    ParamSlider {
                        Layout.fillWidth:   true
                        divider:            true
                        label:              qsTranslate(_json, "Aggressiveness")
                        fact:               stagedFacts.fact("AUTOTUNE_AGGR")
                        lowText:            qsTr("Soft")
                        highText:           qsTr("Crisp")
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        divider:            true
                        label:              qsTranslate(_json, "Minimum D gain")
                        fact:               stagedFacts.fact("AUTOTUNE_MIN_D")
                    }
                    StepList {
                        Layout.fillWidth:   true
                        Layout.topMargin:   ScreenTools.defaultFontPixelHeight * 0.6
                        steps: [
                            qsTr("Take off in calm weather and hover in Altitude Hold."),
                            qsTr("Turn the switch on. The vehicle shakes each axis by itself; the sticks take over at any time."),
                            qsTr("When it is done, land and disarm with the switch still on. Only then the result is saved.")
                        ]
                    }
                }

                ParamSection {
                    Layout.fillWidth:   true
                    visible:            _shown("In Flight Tuning")
                    heading:            qsTranslate(_json, "In Flight Tuning")

                    ParamChoice {
                        id:                 tuneChoice
                        Layout.fillWidth:   true
                        label:              qsTranslate(_json, "RC Channel 6 Option (Tuning)")
                        fact:               stagedFacts.fact("TUNE")
                    }
                    // Without a parameter to tune they do nothing
                    ParamNumber {
                        id:                 tuneMin
                        Layout.fillWidth:   true
                        visible:            fact !== null && (Number(tuneChoice.value) !== 0 || staged)
                        divider:            true
                        label:              qsTranslate(_json, "Min")
                        description:        qsTr("With the knob at its lowest")
                        fact:               stagedFacts.fact("TUNE_MIN")
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        visible:            fact !== null && (Number(tuneChoice.value) !== 0 || staged)
                        divider:            true
                        label:              qsTranslate(_json, "Max")
                        description:        qsTr("With the knob at its highest")
                        fact:               stagedFacts.fact("TUNE_MAX")
                    }
                }
            }
        }
    }
}
