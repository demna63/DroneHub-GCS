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
                        fact:               stagedFacts.fact(_prefix + "PWM_TYPE")
                    }
                    ParamNumber { Layout.fillWidth: true; label: qsTr("Output PWM min");  fact: stagedFacts.fact(_prefix + "PWM_MIN") }
                    ParamNumber { Layout.fillWidth: true; label: qsTr("Output PWM max");  fact: stagedFacts.fact(_prefix + "PWM_MAX") }
                    ParamNumber { Layout.fillWidth: true; label: qsTr("Spin when armed"); fact: stagedFacts.fact(_prefix + "SPIN_ARM") }
                    ParamNumber { Layout.fillWidth: true; label: qsTr("Spin minimum");    fact: stagedFacts.fact(_prefix + "SPIN_MIN") }
                    ParamNumber { Layout.fillWidth: true; label: qsTr("Spin maximum");    fact: stagedFacts.fact(_prefix + "SPIN_MAX") }
                    ParamChoice {
                        Layout.fillWidth:   true
                        visible:            _dshot && fact !== null
                        label:              qsTr("DShot ESC type")
                        fact:               stagedFacts.fact("SERVO_DSHOT_ESC")
                    }
                    ParamChoice {
                        Layout.fillWidth:   true
                        visible:            _dshot && fact !== null
                        label:              qsTr("DShot output rate")
                        fact:               stagedFacts.fact("SERVO_DSHOT_RATE")
                    }
                }

                ParamSection {
                    Layout.fillWidth:   true
                    visible:            _calibration !== null
                    heading:            qsTr("Calibration")

                    readonly property bool _ready: !!_calibration && _calibration.rawValue === 3

                    ParamNote { warning: true; text: qsTr("WARNING: Remove props prior to calibration!") }
                    // Starts at the next power-up, so it is written like any other parameter
                    SettingButton {
                        Layout.topMargin:   ScreenTools.defaultFontPixelHeight * 0.4
                        text:               qsTr("Calibrate")
                        enabled:            !!_calibration && _calibration.rawValue === 0 && !QGroundControl.corePlugin.stagedParameters.writing
                        onClicked:          QGroundControl.corePlugin.stagedParameters.set(_calibration, 3)
                    }
                    ParamNote { text: parent._ready ? qsTr("Now perform these steps:") : qsTr("Click Calibrate to start, then:") }
                    ColumnLayout {
                        Layout.fillWidth:   true
                        spacing:            0
                        opacity:            parent._ready ? 1 : 0.6

                        ParamNote { text: qsTr("- Disconnect USB and battery so flight controller powers down") }
                        ParamNote { text: qsTr("- Connect the battery") }
                        ParamNote { text: qsTr("- The arming tone will be played (if the vehicle has a buzzer attached)") }
                        ParamNote { text: qsTr("- If using a flight controller with a safety button press it until it displays solid red") }
                        ParamNote { text: qsTr("- You will hear a musical tone then two beeps") }
                        ParamNote { text: qsTr("- A few seconds later you should hear a number of beeps (one for each battery cell you're using)") }
                        ParamNote { text: qsTr("- And finally a single long beep indicating the end points have been set and the ESC is calibrated") }
                        ParamNote { text: qsTr("- Disconnect the battery and power up again normally") }
                    }
                }
            }
        }
    }
}
