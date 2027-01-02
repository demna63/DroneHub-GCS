import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

import Custom

/// ArduPilot ESC page. MOT_* on Copter, Rover and Sub, Q_M_* on QuadPlane. Every change is staged.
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

            readonly property bool   _quadPlane:    !controller.parameterExists(-1, "MOT_PWM_TYPE") && controller.parameterExists(-1, "Q_M_PWM_TYPE")
            readonly property string _prefix:       _quadPlane ? "Q_M_" : "MOT_"
            readonly property var    _type:         stagedFacts.view(_prefix + "PWM_TYPE")
            /// 4...7: DShot150 to DShot1200
            readonly property bool   _dshot:        !!_type && _type.rawValue >= 4 && _type.rawValue <= 7
            /// What the vehicle has confirmed: the Fact can hold the new value before it answers
            readonly property real   _calibrationState: {
                const stage = QGroundControl.corePlugin.stagedParameters
                void(stage.revision)
                return _calibration ? (void(_calibration.value), Number(stage.vehicleValue(_calibration))) : NaN
            }
            readonly property var    _calibration:  stagedFacts.fact(_quadPlane ? "Q_ESC_CAL" : "ESC_CALIBRATION")

            ColumnLayout {
                id:         column
                spacing:    0
                width:      configPage.pageWidth

                ParamSection {
                    Layout.fillWidth:   true
                    heading:            qsTr("Configuration")

                    ParamChoice {
                        Layout.fillWidth:   true
                        label:              qsTr("Output type")
                        description:        qsTr("Requires vehicle reboot")
                        caution:            staged
                        fact:               stagedFacts.fact(_prefix + "PWM_TYPE")
                    }
                    ParamChoice {
                        Layout.fillWidth:   true
                        visible:            _dshot && fact !== null
                        divider:            true
                        label:              qsTr("DShot ESC type")
                        fact:               stagedFacts.fact("SERVO_DSHOT_ESC")
                    }
                    ParamChoice {
                        Layout.fillWidth:   true
                        visible:            _dshot && fact !== null
                        divider:            true
                        label:              qsTr("DShot output rate")
                        fact:               stagedFacts.fact("SERVO_DSHOT_RATE")
                    }
                    ParamNumber { Layout.fillWidth: true; divider: true; label: qsTr("Output PWM min");  fact: stagedFacts.fact(_prefix + "PWM_MIN") }
                    ParamNumber { Layout.fillWidth: true; divider: true; label: qsTr("Output PWM max");  fact: stagedFacts.fact(_prefix + "PWM_MAX") }
                }

                MotorSpinSection {
                    Layout.fillWidth:   true
                    facts:              stagedFacts
                    prefix:             _prefix
                }

                ParamSection {
                    Layout.fillWidth:   true
                    visible:            _calibration !== null
                    heading:            qsTr("Calibration")

                    readonly property bool _ready: _calibrationState === 3

                    ParamNote { warning: true; text: qsTr("WARNING: Remove props prior to calibration!") }
                    // Starts at the next power-up, so it is written like any other parameter
                    SettingButton {
                        Layout.topMargin:   ScreenTools.defaultFontPixelHeight * 0.4
                        text:               qsTr("Calibrate")
                        enabled:            _calibrationState === 0 && !QGroundControl.corePlugin.stagedParameters.writing
                        onClicked:          QGroundControl.corePlugin.stagedParameters.set(_calibration, 3)
                    }
                    ParamNote { text: parent._ready ? qsTr("Now perform these steps:") : qsTr("Click Calibrate to start, then:") }
                    StepList {
                        Layout.fillWidth:   true
                        Layout.topMargin:   Math.round(ScreenTools.defaultFontPixelHeight / 4)
                        opacity:            parent._ready ? 1 : 0.6
                        steps: [
                            qsTr("- Disconnect USB and battery so flight controller powers down"),
                            qsTr("- Connect the battery"),
                            qsTr("- The arming tone will be played (if the vehicle has a buzzer attached)"),
                            qsTr("- If using a flight controller with a safety button press it until it displays solid red"),
                            qsTr("- You will hear a musical tone then two beeps"),
                            qsTr("- A few seconds later you should hear a number of beeps (one for each battery cell you're using)"),
                            qsTr("- And finally a single long beep indicating the end points have been set and the ESC is calibrated"),
                            qsTr("- Disconnect the battery and power up again normally")
                        ]
                    }
                }
            }
        }
    }
}
