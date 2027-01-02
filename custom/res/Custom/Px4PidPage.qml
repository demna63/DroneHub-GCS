import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

import Custom

/// PX4 PID page of a multirotor (also of a VTOL) or a plane: one controller and one axis at a time, what was asked and what the vehicle did, and
/// the gains below. Gains wait until they are written, in flight by holding the button.
StagedSetupPage {
    id:             configPage
    pageComponent:  pageComponent
    allowInFlight:  true

    property bool plane: false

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
            property int           loopIndex:   0
            property int           axisIndex:   0
            /// Start and stop also change the flight mode
            property bool          autoMode:    false
            property bool          autoTune:    false

            readonly property var _rateHelp:    ({ K: qsTr("Overall strength"), D: qsTr("Brake"), I: qsTr("Holds against wind") })
            readonly property var _speedHelp:   ({ P: qsTr("Strength"), I: qsTr("Holds against wind"), D: qsTr("Brake") })
            /// The controllers from the inside out, each with its axes: id is for tests, read() gives [asked, got]
            readonly property var loops: configPage.plane ? _planeLoops : _copterLoops
            readonly property var _copterLoops: [
                { id: "RateController",     name: qsTr("Rate"),     unit: "deg/s", mode: Vehicle.ModeRateAndAttitude, seconds: 3, judged: true, gain: "K",
                  axes: [
                    { id: "Roll",  name: qsTr("Roll"),  read: v => [v.setpoint.rollRate.value, v.rollRate.value],
                      gains: [["K", "MC_ROLLRATE_K", 0.3, 3], ["D", "MC_ROLLRATE_D", 0.0004, 0.01], ["I", "MC_ROLLRATE_I", 0.1, 0.5]] },
                    { id: "Pitch", name: qsTr("Pitch"), read: v => [v.setpoint.pitchRate.value, v.pitchRate.value],
                      gains: [["K", "MC_PITCHRATE_K", 0.3, 3], ["D", "MC_PITCHRATE_D", 0.0004, 0.01], ["I", "MC_PITCHRATE_I", 0.1, 0.5]] },
                    { id: "Yaw",   name: qsTr("Yaw"),   read: v => [v.setpoint.yawRate.value, v.yawRate.value],
                      gains: [["K", "MC_YAWRATE_K", 0.3, 3], ["I", "MC_YAWRATE_I", 0.04, 0.4]] }
                  ], help: _rateHelp },
                { id: "AttitudeController", name: qsTr("Angle"),    unit: "deg",   mode: Vehicle.ModeRateAndAttitude, seconds: 8, judged: true, gain: "P",
                  axes: [
                    { id: "Roll",  name: qsTr("Roll"),  read: v => [v.setpoint.roll.value, v.roll.value],       gains: [["P", "MC_ROLL_P", 1, 14]] },
                    { id: "Pitch", name: qsTr("Pitch"), read: v => [v.setpoint.pitch.value, v.pitch.value],     gains: [["P", "MC_PITCH_P", 1, 14]] },
                    { id: "Yaw",   name: qsTr("Yaw"),   read: v => [v.setpoint.yaw.value, v.heading.value],     gains: [["P", "MC_YAW_P", 1, 5]], centred: true }
                  ], help: ({ P: qsTr("How fast it takes the angle") }) },
                { id: "VelocityController", name: qsTr("Velocity"), unit: "m/s",   mode: Vehicle.ModeVelocityAndPosition, seconds: 8, judged: false,
                  axes: [
                    { id: "Horizontal", name: qsTr("Horizontal"), sideways: true, read: v => [v.localPositionSetpoint.vy.rawValue, v.localPosition.vy.rawValue],
                      gains: [["P", "MPC_XY_VEL_P_ACC", 1.2, 5], ["I", "MPC_XY_VEL_I_ACC", 0.2, 10], ["D", "MPC_XY_VEL_D_ACC", 0.1, 2]] },
                    { id: "Vertical",   name: qsTr("Vertical"),   read: v => [v.localPositionSetpoint.vz.rawValue, v.localPosition.vz.rawValue],
                      gains: [["P", "MPC_Z_VEL_P_ACC", 2, 15], ["I", "MPC_Z_VEL_I_ACC", 0.2, 3], ["D", "MPC_Z_VEL_D_ACC", 0, 2]] }
                  ], help: _speedHelp },
                { id: "PositionController", name: qsTr("Position"), unit: "m",     mode: Vehicle.ModeVelocityAndPosition, seconds: 50, judged: false,
                  axes: [
                    { id: "Horizontal", name: qsTr("Horizontal"), sideways: true, centred: true, read: v => [v.localPositionSetpoint.y.rawValue, v.localPosition.y.rawValue],
                      gains: [["P", "MPC_XY_P", 0, 2]] },
                    { id: "Vertical",   name: qsTr("Vertical"),   centred: true, read: v => [v.localPositionSetpoint.z.rawValue, v.localPosition.z.rawValue],
                      gains: [["P", "MPC_Z_P", 0, 2]] }
                  ], help: ({ P: qsTr("How fast it returns to the place") }) }
            ]
            // The ranges are those of PX4 where QGroundControl goes beyond them (FW_YR_I)
            readonly property var _planeLoops: [
                { id: "RateController",     name: qsTr("Rate"),     unit: "deg/s", mode: Vehicle.ModeRateAndAttitude, seconds: 3, judged: true,
                  axes: [
                    { id: "Roll",  name: qsTr("Roll"),  read: v => [v.setpoint.rollRate.value, v.rollRate.value],
                      gains: [["FF", "FW_RR_FF", 0, 10], ["P", "FW_RR_P", 0, 1], ["I", "FW_RR_I", 0, 0.5], ["D", "FW_RR_D", 0, 1]] },
                    { id: "Pitch", name: qsTr("Pitch"), read: v => [v.setpoint.pitchRate.value, v.pitchRate.value],
                      gains: [["FF", "FW_PR_FF", 0, 10], ["P", "FW_PR_P", 0, 1], ["I", "FW_PR_I", 0, 0.5], ["D", "FW_PR_D", 0, 1]] },
                    { id: "Yaw",   name: qsTr("Yaw"),   read: v => [v.setpoint.yawRate.value, v.yawRate.value],
                      gains: [["FF", "FW_YR_FF", 0, 10], ["P", "FW_YR_P", 0, 1], ["I", "FW_YR_I", 0, 10], ["D", "FW_YR_D", 0, 1], [qsTr("Roll → yaw"), "FW_RLL_TO_YAW_FF", 0, 1, qsTr("Against the nose turning away in a roll")]] }
                  ], help: ({ FF: qsTr("How far the surface goes at once"), P: qsTr("Corrects the rest"), I: qsTr("Holds the trim"), D: qsTr("Brake") }),
                  note: qsTr("First FF, until the plane reaches what is asked, then a fifth less. Then P, until it twitches, and half of that. I last. Tune roll before pitch.") },
                { id: "AttitudeController", name: qsTr("Angle"),    unit: "deg",   mode: Vehicle.ModeRateAndAttitude, seconds: 8, judged: true,
                  axes: [
                    { id: "Roll",  name: qsTr("Roll"),  read: v => [v.setpoint.roll.value, v.roll.value],       gains: [[qsTr("Time"), "FW_R_TC", 0.4, 1]] },
                    { id: "Pitch", name: qsTr("Pitch"), read: v => [v.setpoint.pitch.value, v.pitch.value],     gains: [[qsTr("Time"), "FW_P_TC", 0.2, 1]] }
                  ], help: ({ [qsTr("Time")]: qsTr("Less: takes the angle faster") }),
                  note: qsTr("Tune the rate first. Change a little at a time and try it in the air.") }
            ]
            readonly property var  loop:        loops[loopIndex]
            readonly property var  axis:        loop.axes[axisIndex]
            /// Rate and angle: with the flight mode switch and autotune, as their targets come from the sticks
            readonly property bool _attitude:   loop.mode === Vehicle.ModeRateAndAttitude
            /// [{ label, help, fact, from, to }] of the axis
            readonly property var  gains: axis.gains.map(gain => ({
                label: gain[0], help: gain[4] ?? loop.help[gain[0]], fact: stagedFacts.fact(gain[1]), from: gain[2], to: gain[3]
            })).filter(gain => gain.fact)

            /// What the vehicle has now: a change here starts the measurement anew
            readonly property string _flown: gains.map(gain => (void(gain.fact.value), void(stage.revision), stage.vehicleValue(gain.fact))).join()
            on_FlownChanged: scope.judgeAnew()

            /// Gains to come back to, by controller and axis
            property var _saved: ({})
            readonly property string _key: loop.id + axis.id
            function saveGains() {
                const saved = Object.assign({}, _saved)
                // Not valueString: it rounds
                saved[_key] = gains.map(gain => ({ label: gain.label, fact: gain.fact, text: stage.numberText(gain.fact, stage.vehicleValue(gain.fact)) }))
                _saved = saved
            }
            function restoreGains() {
                for (const entry of _saved[_key] || []) {
                    stage.set(entry.fact, entry.text)
                }
            }
            /// A controller opens as a new page does: the chart runs, by hand, the flight mode is left alone
            function show(loopNew, axisNew) {
                if (loopNew === loopIndex && axisNew === axisIndex) {
                    return
                }
                const modeBefore = loop.mode
                if (loopNew !== loopIndex) {
                    autoMode = false
                    autoTune = false
                    axisIndex = 0
                    loopIndex = loopNew
                    scope.seconds = loop.seconds
                    scope.running = true
                }
                axisIndex = axisNew
                if (vehicle && loop.mode !== modeBefore) {
                    vehicle.setPIDTuningTelemetryMode(loop.mode)
                }
                scope.clear()
                if (!_saved[_key]) {
                    saveGains()
                }
            }

            readonly property string _modeOfButton: !vehicle ? "" : scope.running ? vehicle.pauseFlightMode : vehicle.stabilizedFlightMode
            readonly property bool   _holdToSwitch: autoMode && !!vehicle && vehicle.armed
            function startStop() {
                const mode = _modeOfButton
                scope.running = !scope.running
                if (autoMode && vehicle) {
                    vehicle.flightMode = mode
                }
            }

            Component.onCompleted: {
                // The vehicle sends the setpoint at this rate only on request
                vehicle.setPIDTuningTelemetryMode(loop.mode)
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

            component Quiet: Text {
                color:          Theme.textOnGlassQuiet
                font.family:    Theme.fontFamilyUi
                font.pixelSize: Math.round(13 * page._k)
            }
            component Strong: Text {
                color:          Theme.textPrimary
                font.family:    Theme.fontFamilyUi
                font.weight:    Font.DemiBold
            }
            component GuideLink: SettingButton {
                property string anchor
                text:           "?"
                onClicked:      Qt.openUrlExternally("https://docs.px4.io/main/en/config_mc/pid_tuning_guide_multicopter.html#" + anchor)
            }

            ColumnLayout {
                id:         column
                spacing:    Math.round(14 * page._k)
                width:      configPage.pageWidth

                Flow {
                    Layout.fillWidth:   true
                    spacing:            Math.round(10 * page._k)

                    Repeater {
                        // Two and two where four do not fit side by side
                        model: page.loops.length < 4 ? [page.loops.map((loop, i) => i)] : column.width < 500 * page._k ? [[0, 1], [2, 3]] : [[0, 1, 2, 3]]
                        SegmentSwitch {
                            required property var modelData
                            options:    modelData.map(i => page.loops[i].name)
                            current:    modelData.indexOf(page.loopIndex)
                            nameOf:     (index) => "pidTuning_tab_" + page.loops[modelData[index]].id
                            onChosen:   (index) => page.show(modelData[index], 0)
                        }
                    }
                    SegmentSwitch {
                        options:    page.loop.axes.map(axis => axis.name)
                        current:    page.axisIndex
                        nameOf:     (index) => "pidTuning_axisButton_" + (page.loop.axes[index] ? page.loop.axes[index].id : "")
                        onChosen:   (index) => page.show(page.loopIndex, index)
                    }
                }

                PidScope {
                    id:                 scope
                    Layout.fillWidth:   true
                    angle:              page.loop.id === "AttitudeController"
                    yaw:                page.axis.id === "Yaw"
                    follows:            angle && yaw || page.loop.id === "PositionController"
                    minHalfRange:       !page._attitude ? 1 : angle ? 5 : 10
                    seconds:            page.loops[0].seconds
                    mostSeconds:        60
                    // A plane answers slower than a multirotor
                    mostLag:            configPage.plane ? 1.2 : 0.4
                    unit:               page.loop.unit
                    target:             () => page.vehicle ? page.axis.read(page.vehicle)[0] : NaN
                    response:           () => page.vehicle ? page.axis.read(page.vehicle)[1] : NaN
                }

                Flow {
                    Layout.fillWidth:   true
                    spacing:            Math.round(10 * page._k)

                    // Says which flight mode it sets, and must be held while the vehicle is armed
                    SettingButton {
                        objectName: "pidRun"
                        text:       (scope.running ? qsTranslate("PIDTuning", "Stop") : qsTranslate("PIDTuning", "Start")) + (page.autoMode ? " → " + page._modeOfButton : "")
                        needsHold:  page._holdToSwitch
                        onClicked:  if (!needsHold) { page.startStop() }
                        onHeld:     page.startStop()
                    }
                    SettingButton {
                        text:       qsTranslate("PIDTuning", "Clear")
                        onClicked:  scope.clear()
                    }
                    Row {
                        visible:    page._attitude
                        spacing:    Math.round(10 * page._k)
                        ToggleButton {
                            id:             autoModeSwitch
                            objectName:     "pidAutoMode"
                            on:             page.autoMode
                            Accessible.name: autoModeText.text
                            onClicked: {
                                page.autoMode = !page.autoMode
                                if (page.autoMode) {
                                    scope.running = false
                                }
                            }
                        }
                        Text {
                            id:                     autoModeText
                            anchors.verticalCenter: parent.verticalCenter
                            width:                  Math.min(implicitWidth, column.width - autoModeSwitch.width - parent.spacing)
                            text:                   qsTranslate("PIDTuning", "Automatic Flight Mode Switching")
                            wrapMode:               Text.WordWrap
                            color:                  Theme.textPrimary
                            font.family:            Theme.fontFamilyUi
                            font.pixelSize:         Math.round(15 * page._k)
                        }
                    }
                }
                ParamNote {
                    objectName: "pidHoldNote"
                    visible:    page._holdToSwitch
                    warning:    true
                    text:       qsTranslate("PIDTuning", "Hold the button for a second: it changes the flight mode")
                }
                ParamNote {
                    visible:    page.axis.sideways === true
                    text:       qsTr("The chart shows the movement to the east and west.")
                }
                ParamNote {
                    visible:    page.axis.centred === true
                    text:       qsTr("There is something to follow only while the stick is centred.")
                }

                GridLayout {
                    Layout.fillWidth:   true
                    visible:            page.loop.judged && !page.autoTune
                    columns:            width < 560 * page._k ? 1 : 2
                    columnSpacing:      Math.round(32 * page._k)
                    rowSpacing:         Math.round(10 * page._k)

                    Row {
                        Layout.alignment:   Qt.AlignTop
                        spacing:            Math.round(24 * page._k)
                        Repeater {
                            model: [{ label: qsTr("Overshoot"), text: isNaN(scope.overshoot) ? Theme.emptyValue : Math.round(scope.overshoot * 100) + " %" },
                                    { label: qsTr("Delay"), text: isNaN(scope.delay) ? Theme.emptyValue : (scope.delay >= scope.mostLag ? "> " : "") + Math.round(scope.delay * 100) * 10 + " ms" }]
                            Column {
                                required property var modelData
                                width: Math.round(108 * page._k)
                                Quiet { text: parent.modelData.label }
                                Strong { text: parent.modelData.text; font.pixelSize: Math.round(20 * page._k) }
                            }
                        }
                    }
                    Column {
                        Layout.fillWidth:       true
                        Layout.preferredWidth:  1
                        Layout.alignment:       Qt.AlignTop
                        // Its limits are those of a multirotor
                        visible:                !!page.loop.gain
                        Quiet { text: qsTr("What it looks like") }
                        Strong {
                            objectName:     "pidAdvice"
                            width:          parent.width
                            // Room for two lines: the gains below must not move under the pointer
                            height:         Math.max(implicitHeight, Math.round(44 * page._k))
                            wrapMode:       Text.WordWrap
                            font.pixelSize: Math.round(16 * page._k)
                            text: {
                                switch (scope.verdict) {
                                case "still":     return qsTr("Too little movement: tilt with the stick a few times")
                                case "unclear":   return qsTr("Does not follow clearly, nothing to advise")
                                case "overshoot": return qsTr("Overshoots: lower %1 a little").arg(page.loop.gain)
                                case "slow":      return qsTr("Sluggish: raise %1 a little").arg(page.loop.gain)
                                case "good":      return qsTr("Follows well")
                                default:          return qsTr("Measuring")
                                }
                            }
                        }
                    }
                }

                SegmentSwitch {
                    visible:    page._attitude
                    options:    [qsTr("Automatic"), qsTr("By hand")]
                    current:    page.autoTune ? 0 : 1
                    nameOf:     (index) => index === 0 ? "pidAutoTune" : "pidByHand"
                    onChosen:   (index) => page.autoTune = index === 0
                }

                // Autotune of PX4: it moves the vehicle by itself, so its warning is asked for every start
                ColumnLayout {
                    id:                 autotune
                    Layout.fillWidth:   true
                    visible:            page.autoTune
                    spacing:            Math.round(10 * page._k)
                    readonly property var manager: page.vehicle ? page.vehicle.autotune : null
                    readonly property string planeWarning: qsTr("Auto-tuning shakes the plane around each axis. Before you start:") + "\n\n"
                                                         + "1. " + qsTr("The plane already flies steadily and is trimmed.") + "\n"
                                                         + "2. " + qsTr("There is height and room around it.") + "\n"
                                                         + "3. " + qsTr("You are ready to change the flight mode: that stops it. The sticks do not.")

                    ParamNote {
                        warning:    true
                        text:       qsTr("The vehicle moves by itself during auto-tuning. It starts only in the air; move the sticks to abort it.")
                        visible:    !configPage.plane
                    }
                    ParamNote {
                        objectName: "pidAutotunePlane"
                        warning:    true
                        // PX4: fw_autotune_attitude_control stops on a change of the flight mode, not on the sticks
                        text:       qsTr("The plane moves by itself during auto-tuning. It starts only in the air; the sticks do not stop it, a change of the flight mode does.")
                        visible:    configPage.plane
                    }
                    SettingButton {
                        id:         autotuneButton
                        objectName: "pidStartAutotune"
                        text:       qsTranslate("AutotuneUI", "Start AutoTune")
                        enabled:    !!page.vehicle && page.vehicle.flying && !page.vehicle.landing && !!autotune.manager && !autotune.manager.autotuneInProgress
                        onClicked:  QGroundControl.showMessageDialog(configPage, text,
                                                                     configPage.plane ? autotune.planeWarning : qsTranslate("AutotuneUI", "WARNING!\
        \n\nThe auto-tuning procedure should be executed with caution and requires the vehicle to fly stable enough before attempting the procedure! \
        \n\nBefore starting the auto-tuning process, make sure that: \
        \n1. You have read the auto-tuning guide and have followed the preliminary steps \
        \n2. The current control gains are good enough to stabilize the drone in presence of medium disturbances \
        \n3. You are ready to abort the auto-tuning sequence by moving the RC sticks, if anything unexpected happens. \
        \n\nClick Ok to start the auto-tuning process.\n"),
                                                                     Dialog.Ok | Dialog.Cancel,
                                                                     function() { autotune.manager.autotuneRequest() })
                    }
                    Text {
                        objectName:         "pidAutotuneStatus"
                        Layout.fillWidth:   true
                        visible:            text !== ""
                        text:               autotune.manager ? autotune.manager.autotuneStatus : ""
                        wrapMode:           Text.WordWrap
                        color:              Theme.textPrimary
                        font.family:        Theme.fontFamilyUi
                        font.pixelSize:     Math.round(15 * page._k)
                    }
                    Rectangle {
                        Layout.fillWidth:       true
                        Layout.maximumWidth:    Math.round(420 * page._k)
                        implicitHeight:         Math.round(6 * page._k)
                        radius:                 height / 2
                        color:                  Theme.fieldFill
                        Rectangle {
                            width:  parent.width * (autotune.manager ? Math.max(0, Math.min(1, autotune.manager.autotuneProgress)) : 0)
                            height: parent.height
                            radius: parent.radius
                            color:  Theme.textPrimary
                        }
                    }
                }

                GridLayout {
                    Layout.fillWidth:   true
                    visible:            !page.autoTune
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
                            Layout.maximumWidth: Math.round(300 * page._k)
                            label:              modelData.label
                            description:        modelData.help
                            fact:               modelData.fact
                            from:               modelData.from
                            to:                 modelData.to
                        }
                    }
                }

                ParamNote {
                    visible:    !page.autoTune
                    text:       page.loop.note ? page.loop.note
                              : page.loop.judged ? qsTranslate("APMAdvancedTuningCopterComponent", "The advice is an estimate from telemetry. Fast vibration does not show here: if the motors sound rough or get hot, lower D. Change a little at a time and try it in the air.")
                                                 : qsTr("Tune the rate and the angle first. Change a little at a time and try it in the air.")
                }

                ColumnLayout {
                    Layout.fillWidth:   true
                    visible:            !page.autoTune
                    spacing:            0
                    ParamNote {
                        readonly property var _list: page._saved[page._key] || []
                        text: qsTranslate("PIDTuning", "Clipboard Values:") + " " + _list.map(entry => entry.label + "\u00a0" + entry.text).join(", ")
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

                ParamSection {
                    Layout.fillWidth:   true
                    heading:            qsTr("While tuning")

                    ParamChoice {
                        Layout.fillWidth:   true
                        visible:            fact !== null && page.loop.id === "RateController"
                        label:              qsTranslate("PX4TuningComponentCopterRate", "Airmode")
                        description:        qsTranslate("PX4TuningComponentCopterRate", "Disable it during tuning")
                        fact:               stagedFacts.fact("MC_AIRMODE")
                        GuideLink { anchor: "airmode-mixer-saturation"; Accessible.name: qsTranslate("PX4TuningComponentCopterRate", "About airmode") }
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        visible:            fact !== null && page.loop.id === "RateController"
                        label:              qsTranslate("PX4TuningComponentCopterRate", "Thrust curve")
                        fact:               stagedFacts.fact("THR_MDL_FAC")
                        GuideLink { anchor: "thrust-curve"; Accessible.name: qsTranslate("PX4TuningComponentCopterRate", "About the thrust curve") }
                    }
                    ParamChoice {
                        Layout.fillWidth:   true
                        visible:            fact !== null && !page._attitude
                        label:              qsTranslate("PX4TuningComponentCopterVelocity", "Position control mode")
                        description:        qsTranslate("PX4TuningComponentCopterVelocity", "Set this to 'simple' during tuning")
                        fact:               stagedFacts.fact("MPC_POS_MODE")
                    }
                    visible: !configPage.plane && page.loop.id !== "AttitudeController"
                }
            }
        }
    }
}
