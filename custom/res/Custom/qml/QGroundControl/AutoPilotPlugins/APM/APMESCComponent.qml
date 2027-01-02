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

                ParamSection {
                    id:                 spin
                    Layout.fillWidth:   true
                    visible:            _spinHandles.length > 0 || spinMax.visible
                    heading:            qsTranslate("MotorComponent", "Motors")

                    // Constant while the user drags: depends on the vehicle only
                    readonly property var  _spinHandles: {
                        const arm = stagedFacts.fact(_prefix + "SPIN_ARM"), low = stagedFacts.fact(_prefix + "SPIN_MIN")
                        return arm && low ? [{ fact: arm, label: qsTr("Spin when armed"), factor: 100, step: 0.01, zone: Theme.meterTrack },
                                             { fact: low, label: qsTr("Spin minimum"), factor: 100, step: 0.01, zone: Theme.holdFill }] : []
                    }
                    readonly property var  _arm:    stagedFacts.view(_prefix + "SPIN_ARM")
                    readonly property var  _low:    stagedFacts.view(_prefix + "SPIN_MIN")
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
                                    ? qsTranslate("PowerPage", "\"%1\" must be lower than \"%2\"").arg(qsTr("Spin when armed")).arg(qsTr("Spin minimum")) : ""
                    }
                    ParamNote {
                        warning:    true
                        visible:    !!spin._arm && spin._arm.value <= 0
                        text:       qsTr("At 0 the propellers stand still on an armed vehicle, and it looks safe")
                    }
                    ParamNumber { Layout.fillWidth: true; label: qsTr("Spin when armed"); fact: stagedFacts.fact(_prefix + "SPIN_ARM") }
                    ParamNumber { Layout.fillWidth: true; divider: true; label: qsTr("Spin minimum"); fact: stagedFacts.fact(_prefix + "SPIN_MIN") }
                    ParamNumber { id: spinMax; Layout.fillWidth: true; divider: true; label: qsTr("Spin maximum"); fact: stagedFacts.fact(_prefix + "SPIN_MAX") }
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
                    Column {
                        id:                 steps
                        Layout.fillWidth:   true
                        Layout.topMargin:   Math.round(4 * _k)
                        spacing:            Math.round(10 * _k)
                        opacity:            parent._ready ? 1 : 0.6

                        readonly property real _k: ScreenTools.defaultFontPixelHeight / 16

                        Repeater {
                            model: [
                                qsTr("- Disconnect USB and battery so flight controller powers down"),
                                qsTr("- Connect the battery"),
                                qsTr("- The arming tone will be played (if the vehicle has a buzzer attached)"),
                                qsTr("- If using a flight controller with a safety button press it until it displays solid red"),
                                qsTr("- You will hear a musical tone then two beeps"),
                                qsTr("- A few seconds later you should hear a number of beeps (one for each battery cell you're using)"),
                                qsTr("- And finally a single long beep indicating the end points have been set and the ESC is calibrated"),
                                qsTr("- Disconnect the battery and power up again normally")
                            ]
                            Row {
                                required property int    index
                                required property string modelData
                                spacing: Math.round(12 * steps._k)

                                Rectangle {
                                    id:             disc
                                    width:          Math.round(24 * steps._k)
                                    height:         width
                                    radius:         width / 2
                                    color:          Theme.fieldFill
                                    border.width:   1
                                    border.color:   Theme.fieldEdge
                                    Text {
                                        anchors.centerIn:   parent
                                        text:               index + 1
                                        color:              Theme.textPrimary
                                        font.family:        Theme.fontFamilyUi
                                        font.pixelSize:     Math.round(13 * steps._k)
                                        font.weight:        Font.DemiBold
                                    }
                                }
                                Text {
                                    width:          steps.width - disc.width - parent.spacing
                                    topPadding:     Math.round(3 * steps._k)
                                    // The numbers stand for the dashes of the texts
                                    text:           modelData.replace(/^[-–•]\s*/, "")
                                    color:          Theme.textOnGlass
                                    wrapMode:       Text.WordWrap
                                    font.family:    Theme.fontFamilyUi
                                    font.pixelSize: Math.round(14 * steps._k)
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
