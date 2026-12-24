import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

import Custom

/// ArduPilot servo outputs: live output, function, limits and direction. Every change is staged.
StagedSetupPage {
    id:             configPage
    pageComponent:  pageComponent

    FactPanelController { id: controller }
    StagedFacts { id: stagedFacts; panel: controller }
    ServoOutputMonitorController { id: servoMonitor }

    Component {
        id: pageComponent

        Item {
            width:  availableWidth
            height: column.implicitHeight + configPage.bottomSpace

            readonly property var  _stage:  QGroundControl.corePlugin.stagedParameters
            readonly property real _k:      ScreenTools.defaultFontPixelHeight / 16

            Connections {
                target: servoMonitor
                function onServoValueChanged(servo, pwmValue) {
                    const item = servoRows.itemAt(servo)
                    if (item) {
                        item.pwm = pwmValue
                    }
                }
            }

            ColumnLayout {
                id:         column
                spacing:    Math.round(8 * _k)
                width:      configPage.pageWidth

                ParamSection {
                    Layout.fillWidth:   true
                    heading:            qsTr("Servo Outputs")
                }

                Repeater {
                    id:     servoRows
                    model:  16

                    Rectangle {
                        id: servo
                        required property int index
                        readonly property string prefix:    "SERVO" + (index + 1) + "_"
                        readonly property var functionFact: stagedFacts.fact(prefix + "FUNCTION")
                        readonly property var minView:      stagedFacts.view(prefix + "MIN")
                        readonly property var maxView:      stagedFacts.view(prefix + "MAX")
                        property int pwm: servoMonitor.servoValue(index)

                        Layout.fillWidth:   true
                        visible:            functionFact !== null
                        implicitHeight:     fields.height + Math.round(16 * _k)
                        radius:             Math.round(14 * _k)
                        color:              Theme.fieldFill

                        // One line on a desktop window, two on a narrow one
                        Flow {
                            id:         fields
                            x:          Math.round(14 * _k)
                            y:          Math.round(8 * _k)
                            width:      parent.width - x * 2
                            spacing:    Math.round(8 * _k)

                            Text {
                                width:              Math.round(26 * _k)
                                height:             Math.round(40 * _k)
                                verticalAlignment:  Text.AlignVCenter
                                text:               servo.index + 1
                                color:              Theme.textPrimary
                                font.family:        Theme.fontFamilyUi
                                font.pixelSize:     Math.round(16 * _k)
                                font.weight:        Font.DemiBold
                            }
                            // Output now, between the limits
                            Item {
                                width:  Math.round(92 * _k)
                                height: Math.round(40 * _k)
                                readonly property real ratio: servo.pwm > 0 && servo.minView && servo.maxView && servo.maxView.value > servo.minView.value
                                                              ? Math.max(0, Math.min(1, (servo.pwm - servo.minView.value) / (servo.maxView.value - servo.minView.value))) : 0
                                Accessible.role:    Accessible.Indicator
                                Accessible.name:    qsTr("Position") + " " + pwmText.text

                                Text {
                                    id:                 pwmText
                                    y:                  Math.round(6 * _k)
                                    text:               servo.pwm > 0 ? servo.pwm : Theme.emptyValue
                                    color:              Theme.textPrimary
                                    font.family:        Theme.fontFamilyUi
                                    font.pixelSize:     Math.round(14 * _k)
                                    font.features:      { "tnum": 1 }
                                }
                                Rectangle {
                                    y:      Math.round(29 * _k)
                                    width:  parent.width
                                    height: Math.round(4 * _k)
                                    radius: height / 2
                                    color:  Theme.meterTrack
                                    Rectangle {
                                        width:  parent.width * parent.parent.ratio
                                        height: parent.height
                                        radius: parent.radius
                                        color:  Theme.telemetryAccent
                                    }
                                }
                            }
                            QGCComboBox {
                                id:             functionCombo
                                width:          Math.round(210 * _k)
                                height:         Math.round(40 * _k)
                                leftPadding:    Math.round(14 * _k)
                                enabled:        !_stage.writing
                                model:          servo.functionFact ? servo.functionFact.enumStrings : []
                                currentIndex:   _index()
                                function _index() {
                                    void(_stage.revision)
                                    if (!servo.functionFact) {
                                        return -1
                                    }
                                    void(servo.functionFact.value)
                                    const now = Number(_stage.value(servo.functionFact))
                                    return Array.from(servo.functionFact.enumValues).findIndex(value => Number(value) === now)
                                }
                                function _rebind() { Qt.callLater(() => { functionCombo.currentIndex = Qt.binding(() => functionCombo._index()) }) }
                                onModelChanged: _rebind()
                                onActivated:    (index) => { _stage.set(servo.functionFact, servo.functionFact.enumValues[index]); _rebind() }
                                // enumIndex adds an "Unknown" entry when the vehicle holds a value that is not in the list
                                Component.onCompleted:  if (servo.functionFact) { void(servo.functionFact.enumIndex) }
                                Accessible.name:        qsTr("Function") + " " + (servo.index + 1)
                            }
                            ParamCell { width: Math.round(122 * _k); units: qsTr("Min");  fact: stagedFacts.fact(servo.prefix + "MIN");  Accessible.name: servo.prefix + "MIN" }
                            ParamCell { width: Math.round(122 * _k); units: qsTr("Trim"); fact: stagedFacts.fact(servo.prefix + "TRIM"); Accessible.name: servo.prefix + "TRIM" }
                            ParamCell { width: Math.round(122 * _k); units: qsTr("Max");  fact: stagedFacts.fact(servo.prefix + "MAX");  Accessible.name: servo.prefix + "MAX" }
                            ParamChip {
                                readonly property var fact: stagedFacts.fact(servo.prefix + "REVERSED")
                                readonly property var view: stagedFacts.view(servo.prefix + "REVERSED")
                                height:     Math.round(40 * _k)
                                visible:    fact !== null
                                enabled:    !_stage.writing
                                text:       qsTr("Reversed")
                                on:         !!view && view.value !== 0
                                changed:    { void(_stage.revision); return fact ? _stage.contains(fact) : false }
                                onClicked:  _stage.set(fact, on ? 0 : 1)
                            }
                        }
                    }
                }
            }
        }
    }
}
