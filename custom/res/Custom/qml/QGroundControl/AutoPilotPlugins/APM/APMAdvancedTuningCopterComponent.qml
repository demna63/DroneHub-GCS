import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

import Custom

/// ArduCopter PID page: one axis at a time, what was asked and what the vehicle did, and the four gains below.
/// Gains wait until they are written, in flight by holding the button.
StagedSetupPage {
    id:             configPage
    pageComponent:  pageComponent
    allowInFlight:  true

    FactPanelController { id: controller }
    StagedFacts { id: stagedFacts; panel: controller }

    Component {
        id: pageComponent

        Item {
            id:     page
            width:  availableWidth
            height: column.implicitHeight + configPage.bottomSpace

            readonly property var  vehicle:     QGroundControl.multiVehicleManager.activeVehicle
            readonly property var  stage:       QGroundControl.corePlugin.stagedParameters
            readonly property real _k:          ScreenTools.defaultFontPixelHeight / 16
            property int           axisIndex:   0
            property bool          angle:       false

            readonly property var axes: [
                { name: qsTr("Roll"),  id: "RLL", yaw: false, angle: "roll",    rate: "rollRate",
                  limits: { P: [0.001, 0.5], I: [0.01, 2], D: [0, 0.05], A: [3, 12] } },
                { name: qsTr("Pitch"), id: "PIT", yaw: false, angle: "pitch",   rate: "pitchRate",
                  limits: { P: [0.001, 0.5], I: [0.01, 2], D: [0, 0.05], A: [3, 12] } },
                { name: qsTr("Yaw"),   id: "YAW", yaw: true,  angle: "heading", rate: "yawRate",
                  limits: { P: [0.1, 2.5],   I: [0.01, 1],               A: [3, 12] } }
            ]
            readonly property var axis: axes[axisIndex]
            /// [{ key, label, help, fact, range }] of the axis
            readonly property var gains: [
                { key: "P", label: "P", help: qsTr("Strength") },
                { key: "I", label: "I", help: qsTr("Holds against wind") },
                { key: "D", label: "D", help: qsTr("Brake") },
                { key: "A", label: qsTr("Angle P"), help: qsTr("How fast it takes the angle") }
            ].filter(gain => axis.limits[gain.key]).map(gain => Object.assign({
                fact:   stagedFacts.fact(gain.key === "A" ? "ATC_ANG_" + axis.id + "_P" : "ATC_RAT_" + axis.id + "_" + gain.key),
                range:  axis.limits[gain.key]
            }, gain)).filter(gain => gain.fact)

            /// What the vehicle has now: a change here starts the measurement anew
            readonly property string _flown: gains.map(gain => (void(gain.fact.value), void(stage.revision), stage.vehicleValue(gain.fact))).join()
            on_FlownChanged: scope.judgeAnew()

            /// Gains to come back to, by axis
            property var _saved: ({})
            function saveGains() {
                const saved = Object.assign({}, _saved)
                // Not valueString: it rounds
                saved[axis.id] = gains.map(gain => ({ label: gain.label, fact: gain.fact, text: stage.numberText(gain.fact, stage.vehicleValue(gain.fact)) }))
                _saved = saved
            }
            function restoreGains() {
                for (const entry of _saved[axis.id] || []) {
                    stage.set(entry.fact, entry.text)
                }
            }
            onAxisIndexChanged: {
                scope.clear()
                if (!_saved[axis.id]) {
                    saveGains()
                }
            }
            Component.onCompleted: {
                // The vehicle sends the setpoint (ATTITUDE_TARGET) only on request
                vehicle.setPIDTuningTelemetryMode(Vehicle.ModeRateAndAttitude)
                saveGains()
            }
            Component.onDestruction: {
                if (vehicle) {
                    vehicle.setPIDTuningTelemetryMode(Vehicle.ModeDisabled)
                }
            }
            Connections {
                target: page.vehicle
                function onArmedChanged() {
                    if (page.vehicle.armed) {
                        scope.running = true
                    }
                }
            }

            ColumnLayout {
                id:         column
                spacing:    Math.round(14 * page._k)
                width:      configPage.pageWidth

                Flow {
                    Layout.fillWidth:   true
                    spacing:            Math.round(10 * page._k)

                    SegmentSwitch {
                        options:    page.axes.map(axis => axis.name)
                        current:    page.axisIndex
                        nameOf:     (index) => "pidTuning_axisButton_" + page.axes[index].name.replace(/ /g, "")
                        onChosen:   (index) => page.axisIndex = index
                    }
                    SegmentSwitch {
                        options:    [qsTr("Rate"), qsTr("Angle")]
                        current:    page.angle ? 1 : 0
                        nameOf:     (index) => index ? "pidAngle" : "pidRate"
                        onChosen:   (index) => page.angle = index === 1
                    }
                    SettingButton {
                        objectName: "pidRun"
                        text:       scope.running ? qsTranslate("PIDTuning", "Stop") : qsTranslate("PIDTuning", "Start")
                        onClicked:  scope.running = !scope.running
                    }
                    SettingButton {
                        text:       qsTranslate("PIDTuning", "Clear")
                        onClicked:  scope.clear()
                    }
                }

                PidScope {
                    id:                 scope
                    Layout.fillWidth:   true
                    angle:              page.angle
                    yaw:                page.axis.yaw
                    unit:               page.angle ? "deg" : "deg/s"
                    target:             () => page.vehicle ? page.vehicle.setpoint[page.angle ? (page.axis.yaw ? "yaw" : page.axis.angle) : page.axis.rate].value : NaN
                    response:           () => page.vehicle ? page.vehicle[page.angle ? page.axis.angle : page.axis.rate].value : NaN
                }

                GridLayout {
                    Layout.fillWidth:   true
                    columns:            width < 560 * page._k ? 1 : 2
                    columnSpacing:      Math.round(32 * page._k)
                    rowSpacing:         Math.round(10 * page._k)

                    Row {
                        Layout.alignment:   Qt.AlignTop
                        spacing:            Math.round(24 * page._k)
                        Repeater {
                            model: [{ label: qsTr("Overshoot"), text: isNaN(scope.overshoot) ? Theme.emptyValue : Math.round(scope.overshoot * 100) + " %" },
                                    { label: qsTr("Delay"), text: isNaN(scope.delay) ? Theme.emptyValue : Math.round(scope.delay * 100) * 10 + " ms" }]
                            Column {
                                required property var modelData
                                width: Math.round(108 * page._k)
                                Text {
                                    text:           parent.modelData.label
                                    color:          Theme.textOnGlassQuiet
                                    font.family:    Theme.fontFamilyUi
                                    font.pixelSize: Math.round(13 * page._k)
                                }
                                Text {
                                    text:           parent.modelData.text
                                    color:          Theme.textPrimary
                                    font.family:    Theme.fontFamilyUi
                                    font.pixelSize: Math.round(20 * page._k)
                                    font.weight:    Font.DemiBold
                                }
                            }
                        }
                    }
                    Column {
                        Layout.fillWidth:       true
                        Layout.preferredWidth:  1
                        Layout.alignment:       Qt.AlignTop
                        Text {
                            text:           qsTr("What it looks like")
                            color:          Theme.textOnGlassQuiet
                            font.family:    Theme.fontFamilyUi
                            font.pixelSize: Math.round(13 * page._k)
                        }
                        Text {
                            objectName:     "pidAdvice"
                            width:          parent.width
                            // Room for two lines: the gains below must not move under the pointer
                            height:         Math.max(implicitHeight, Math.round(44 * page._k))
                            wrapMode:       Text.WordWrap
                            color:          Theme.textPrimary
                            font.family:    Theme.fontFamilyUi
                            font.pixelSize: Math.round(16 * page._k)
                            font.weight:    Font.DemiBold
                            text: {
                                switch (scope.verdict) {
                                case "still":     return qsTr("Too little movement: tilt with the stick a few times")
                                case "unclear":   return qsTr("Does not follow clearly, nothing to advise")
                                case "overshoot": return page.angle ? qsTr("Overshoots: lower Angle P a little") : qsTr("Overshoots: lower P a little")
                                case "slow":      return page.angle ? qsTr("Sluggish: raise Angle P a little") : qsTr("Sluggish: raise P a little")
                                case "good":      return qsTr("Follows well")
                                default:                            return qsTr("Measuring")
                                }
                            }
                        }
                    }
                }

                GridLayout {
                    Layout.fillWidth:   true
                    columns:            width < 560 * page._k ? 2 : 4
                    columnSpacing:      Math.round(12 * page._k)
                    rowSpacing:         Math.round(14 * page._k)
                    uniformCellWidths:  true

                    Repeater {
                        model: page.gains
                        GainCell {
                            required property var modelData
                            objectName:         "pidTuning_param_" + modelData.fact.name
                            Layout.fillWidth:   true
                            label:              modelData.label
                            description:        modelData.help
                            fact:               modelData.fact
                            from:               modelData.range[0]
                            to:                 modelData.range[1]
                        }
                    }
                }

                ParamNote {
                    text: qsTr("The advice is an estimate from telemetry. Fast vibration does not show here: if the motors sound rough or get hot, lower D. Change a little at a time and try it in the air.")
                }

                ParamNote {
                    readonly property var _list: page._saved[page.axis.id] || []
                    text: qsTranslate("PIDTuning", "Clipboard Values:") + " " + _list.map(entry => entry.label + " " + entry.text).join(", ")
                }
                Flow {
                    Layout.fillWidth:   true
                    spacing:            Math.round(10 * page._k)
                    SettingButton {
                        objectName: "pidSave"
                        text:       qsTranslate("PIDTuning", "Save To Clipboard")
                        onClicked:  page.saveGains()
                    }
                    SettingButton {
                        objectName: "pidRestore"
                        text:       qsTranslate("PIDTuning", "Restore From Clipboard")
                        enabled:    !page.stage.writing
                        onClicked:  page.restoreGains()
                    }
                }
            }
        }
    }
}
