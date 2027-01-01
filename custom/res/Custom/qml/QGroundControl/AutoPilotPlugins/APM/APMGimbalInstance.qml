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

    readonly property real _k:          ScreenTools.defaultFontPixelHeight / 16
    readonly property bool _narrow:     width < 680 * _k
    readonly property var  _vehicle:    QGroundControl.multiVehicleManager.activeVehicle
    /// This gimbal as the vehicle reports it: ArduPilot numbers the devices as its parameters
    readonly property var  _gimbal: {
        if (!_vehicle || !_vehicle.gimbalController || _vehicle.vehicleLinkManager.communicationLost) {
            return null
        }
        const gimbals = _vehicle.gimbalController.gimbals
        for (let i = 0; i < gimbals.count; i++) {
            const gimbal = gimbals.get(i)
            if (gimbal && Number(gimbal.deviceId.rawValue) === instance) {
                return gimbal
            }
        }
        return null
    }

    /// Numbers side by side
    component Cells: Flow {
        property int columns: 2
        readonly property real cellWidth: Math.floor((width - spacing * (columns - 1)) / columns)
        spacing: Math.round(12 * control._k)
    }
    /// Limits, neutral and retracted position of one axis
    component AxisCells: Cells {
        property string axis            ///< "PITCH"
        property string letter          ///< of the axis in the names of the positions: "Y"
        LabeledCell { width: parent.cellWidth; units: fact ? fact.units : ""; label: qsTr("Min Angle");          fact: stagedFacts.fact(control._prefix + parent.axis + "_MIN") }
        LabeledCell { width: parent.cellWidth; units: fact ? fact.units : ""; label: qsTr("Max Angle");          fact: stagedFacts.fact(control._prefix + parent.axis + "_MAX") }
        LabeledCell { width: parent.cellWidth; units: fact ? fact.units : ""; label: qsTr("Neutral Position");   fact: stagedFacts.fact(control._prefix + "NEUTRAL_" + parent.letter) }
        LabeledCell { width: parent.cellWidth; units: fact ? fact.units : ""; label: qsTr("Retracted Position"); fact: stagedFacts.fact(control._prefix + "RETRACT_" + parent.letter) }
    }
    component AxisDial: ColumnLayout {
        property alias axis:        cells.axis
        property alias letter:      cells.letter
        property alias title:       dial.title
        property alias fromAbove:   dial.fromAbove
        property alias live:        dial.live
        Layout.fillWidth:       true
        Layout.preferredWidth:  1           // both columns the same
        Layout.alignment:       Qt.AlignTop
        spacing:                Math.round(12 * control._k)
        AngleDial {
            id:                 dial
            Layout.fillWidth:   true
            minLabel:           qsTr("Min Angle")
            maxLabel:           qsTr("Max Angle")
            minFact:            stagedFacts.fact(control._prefix + cells.axis + "_MIN")
            maxFact:            stagedFacts.fact(control._prefix + cells.axis + "_MAX")
            neutralFact:        stagedFacts.fact(control._prefix + "NEUTRAL_" + cells.letter)
        }
        AxisCells { id: cells; Layout.fillWidth: true }
        ParamNote {
            Layout.fillWidth:   true
            visible:            dial._low > dial._high
            warning:            true
            text:               qsTranslate("PowerPage", "\"%1\" must be lower than \"%2\"").arg(qsTr("Min Angle")).arg(qsTr("Max Angle"))
        }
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
        heading:            qsTr("Axis Constraints")

        GridLayout {
            Layout.fillWidth:   true
            Layout.topMargin:   Math.round(8 * control._k)
            columns:            control._narrow ? 1 : 2
            columnSpacing:      Math.round(16 * control._k)
            rowSpacing:         Math.round(22 * control._k)
            AxisDial {
                title:  qsTr("Pitch")
                axis:   "PITCH"
                letter: "Y"
                live:   control._gimbal ? control._gimbal.absolutePitch.rawValue : NaN
            }
            AxisDial {
                title:      qsTr("Yaw")
                axis:       "YAW"
                letter:     "Z"
                fromAbove:  true
                live:       control._gimbal ? control._gimbal.bodyYaw.rawValue : NaN
            }
        }
        Text {
            Layout.topMargin:       Math.round(18 * control._k)
            Layout.bottomMargin:    Math.round(8 * control._k)
            text:                   qsTr("Roll")
            color:                  Theme.textPrimary
            font.family:            Theme.fontFamilyUi
            font.pixelSize:         Math.round(15 * control._k)
            font.weight:            Font.DemiBold
        }
        AxisCells {
            Layout.fillWidth:   true
            columns:            control._narrow ? 2 : 4
            axis:               "ROLL"
            letter:             "X"
        }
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
                Cells {
                    id:                     servoCells
                    Layout.fillWidth:       true
                    Layout.bottomMargin:    Math.round(14 * control._k)
                    columns:                control._narrow ? 2 : 4
                    readonly property var reversedFact: output.channel > 0 ? stagedFacts.fact(axisColumn.servoPrefix + "REVERSED") : null

                    LabeledCell { width: servoCells.cellWidth; label: qsTr("Min PWM"); fact: output.channel > 0 ? stagedFacts.fact(axisColumn.servoPrefix + "MIN") : null }
                    LabeledCell { width: servoCells.cellWidth; label: qsTr("Max PWM"); fact: output.channel > 0 ? stagedFacts.fact(axisColumn.servoPrefix + "MAX") : null }
                    LabeledCell {
                        width:  servoCells.cellWidth
                        units:  fact ? fact.units : ""
                        label:  qsTr("Stabilization Lead")
                        fact:   axisColumn.modelData.lead !== "" ? stagedFacts.fact(control._prefix + axisColumn.modelData.lead) : null
                    }
                    Column {
                        width:      servoCells.cellWidth
                        spacing:    Math.round(4 * control._k)
                        visible:    servoCells.reversedFact !== null
                        Text {
                            width:          parent.width
                            height:         Math.round(18 * control._k)
                            elide:          Text.ElideRight
                            text:           qsTr("Servo Reversed")
                            color:          Theme.textOnGlass
                            font.family:    Theme.fontFamilyUi
                            font.pixelSize: Math.round(13 * control._k)
                        }
                        ToggleButton {
                            readonly property var _stage: QGroundControl.corePlugin.stagedParameters
                            on:                 { void(_stage.revision); return servoCells.reversedFact ? Number((void(servoCells.reversedFact.value), _stage.value(servoCells.reversedFact))) > 0 : false }
                            changed:            { void(_stage.revision); return servoCells.reversedFact ? _stage.contains(servoCells.reversedFact) : false }
                            enabled:            !_stage.writing
                            onClicked:          _stage.set(servoCells.reversedFact, on ? 0 : 1)
                            Accessible.name:    axisColumn.modelData.name + ": " + qsTr("Servo Reversed")
                        }
                    }
                }
            }
        }
    }
}
