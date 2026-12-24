import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls
import QGroundControl.AutoPilotPlugins.APM

import Custom

/// Settings of one gimbal (MNTn_*).
ColumnLayout {
    id:         control
    spacing:    0

    property int instance: 1

    readonly property var    _controller:   gimbalParams.controller
    readonly property string _prefix:       "MNT" + instance + "_"
    readonly property var    _type:         stagedFacts.view(_prefix + "TYPE")
    readonly property var    _rcRate:       stagedFacts.view(_prefix + "RC_RATE")

    APMGimbalParams { id: gimbalParams; instance: control.instance }
    StagedFacts { id: stagedFacts; panel: control._controller }

    component Axis: ParamNumber {
        property string param
        Layout.fillWidth:   true
        fact:               stagedFacts.fact(control._prefix + param)
    }

    ParamSection {
        Layout.fillWidth: true

        ParamChoice { Layout.fillWidth: true; label: qsTr("Gimbal Type");  fact: stagedFacts.fact(control._prefix + "TYPE") }
        ParamChoice { Layout.fillWidth: true; label: qsTr("Default Mode"); fact: stagedFacts.fact(control._prefix + "DEFLT_MODE") }
        ParamNote {
            visible:    !gimbalParams.paramsAvailable && !!control._type && control._type.rawValue !== 0
            text:       qsTr("Gimbal settings will be available after rebooting the vehicle.")
        }
    }

    ParamSection {
        Layout.fillWidth:   true
        visible:            gimbalParams.paramsAvailable
        heading:            qsTr("Neutral Position")
        Axis { label: qsTr("Pitch"); param: "NEUTRAL_Y" }
        Axis { label: qsTr("Yaw");   param: "NEUTRAL_Z" }
        Axis { label: qsTr("Roll");  param: "NEUTRAL_X" }
    }
    ParamSection {
        Layout.fillWidth:   true
        visible:            gimbalParams.paramsAvailable
        heading:            qsTr("Retracted Position")
        Axis { label: qsTr("Pitch"); param: "RETRACT_Y" }
        Axis { label: qsTr("Yaw");   param: "RETRACT_Z" }
        Axis { label: qsTr("Roll");  param: "RETRACT_X" }
    }
    ParamSection {
        Layout.fillWidth:   true
        visible:            gimbalParams.paramsAvailable
        heading:            qsTr("Axis Constraints")
        Axis { label: qsTr("Pitch") + ": " + qsTr("Min Angle"); param: "PITCH_MIN" }
        Axis { label: qsTr("Pitch") + ": " + qsTr("Max Angle"); param: "PITCH_MAX" }
        Axis { label: qsTr("Yaw") + ": " + qsTr("Min Angle");   param: "YAW_MIN" }
        Axis { label: qsTr("Yaw") + ": " + qsTr("Max Angle");   param: "YAW_MAX" }
        Axis { label: qsTr("Roll") + ": " + qsTr("Min Angle");  param: "ROLL_MIN" }
        Axis { label: qsTr("Roll") + ": " + qsTr("Max Angle");  param: "ROLL_MAX" }
    }
    ParamSection {
        Layout.fillWidth:   true
        visible:            gimbalParams.paramsAvailable
        heading:            qsTr("RC Targetting")

        Repeater {
            model: [{ name: qsTr("Pitch"), option: 213 }, { name: qsTr("Yaw"), option: 214 }, { name: qsTr("Roll"), option: 212 }]
            ParamAssign {
                required property var modelData
                Layout.fillWidth:   true
                panel:              control._controller
                label:              modelData.name
                paramTemplate:      "RC#_OPTION"
                functionValue:      modelData.option
            }
        }
        ParamLimit {
            Layout.fillWidth:   true
            label:              qsTr("Rate Control")
            description:        qsTr("On: the stick sets the speed of the turn. Off: the stick sets the angle")
            fact:               stagedFacts.fact(control._prefix + "RC_RATE")
            on:                 !!control._rcRate && control._rcRate.rawValue > 0
            onToggled:          (on) => { control._rcRate.rawValue = on ? 90 : 0 }
        }
    }
    ParamSection {
        Layout.fillWidth:   true
        visible:            gimbalParams.paramsAvailable && !!control._type && control._type.rawValue === 1
        heading:            qsTr("Servo Controlled Gimbal")

        Repeater {
            model: [{ name: qsTr("Pitch"), output: 7, lead: "LEAD_PTCH" }, { name: qsTr("Yaw"), output: 6, lead: "" }, { name: qsTr("Roll"), output: 8, lead: "LEAD_RLL" }]
            ColumnLayout {
                id: axisColumn
                required property var modelData
                readonly property string servoPrefix: "SERVO" + output.channel + "_"
                Layout.fillWidth:   true
                spacing:            0

                ParamAssign {
                    id:                 output
                    Layout.fillWidth:   true
                    panel:              control._controller
                    label:              axisColumn.modelData.name + ": " + qsTr("Output Channel")
                    paramTemplate:      "SERVO#_FUNCTION"
                    functionValue:      axisColumn.modelData.output
                }
                ParamSwitch { Layout.fillWidth: true; label: qsTr("Servo Reversed"); fact: output.channel > 0 ? stagedFacts.fact(axisColumn.servoPrefix + "REVERSED") : null }
                ParamNumber { Layout.fillWidth: true; label: qsTr("Min PWM");        fact: output.channel > 0 ? stagedFacts.fact(axisColumn.servoPrefix + "MIN") : null }
                ParamNumber { Layout.fillWidth: true; label: qsTr("Max PWM");        fact: output.channel > 0 ? stagedFacts.fact(axisColumn.servoPrefix + "MAX") : null }
                ParamNumber {
                    Layout.fillWidth:   true
                    label:              qsTr("Stabilization Lead")
                    fact:               axisColumn.modelData.lead !== "" ? stagedFacts.fact(control._prefix + axisColumn.modelData.lead) : null
                }
            }
        }
    }
}
