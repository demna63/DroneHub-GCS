import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

import Custom

/// Motor test: a motor turns while its button is held, three seconds at most, and letting go stops it.
/// The picture shows which one should turn.
SetupPage {
    id:             motorPage
    pageComponent:  pageComponent
    // ArduPilot reports itself armed while it tests a motor, and an armed vehicle closes this page:
    // without the exception the stop would close with it, in the middle of the test
    enabled:        !_disableDueToFlying && (!_disableDueToArmed || _testing)

    /// ArduPilot: letters clockwise from the nose, one motor at a time. Otherwise the numbers of the motors.
    property bool userLetterMotorIndices: false

    readonly property int   _motorTimeoutSecs:  3
    readonly property real  _k:                 ScreenTools.defaultFontPixelHeight / 16

    function motorIndexToString(motorIndex) {
        return userLetterMotorIndices ? String.fromCharCode(65 + motorIndex) : String(motorIndex + 1)
    }

    FactPanelController {
        id: controller
    }

    // Another page takes this one's place while a button is held
    Component.onDestruction: {
        if (controller.vehicle) {
            _stop(controller.vehicle.motorCount === -1 ? 8 : controller.vehicle.motorCount)
        }
    }

    Component {
        id: pageComponent

        GridLayout {
            id:             grid
            readonly property real _width:  Math.min(motorPage.availableWidth - Math.round(16 * _k), Math.round(960 * _k))
            readonly property bool _beside: topView.visible && _width > Math.round(580 * _k)
            width:          _width
            columns:        _beside ? 2 : 1
            columnSpacing:  Math.round(28 * _k)
            rowSpacing:     Math.round(18 * _k)

            readonly property int _count: controller.vehicle.motorCount === -1 ? 8 : controller.vehicle.motorCount

            function _motor(index) {
                return topView.motors.find(motor => motorPage.userLetterMotorIndices ? motor.letter === motorIndexToString(index) : motor.n === index + 1)
            }
            /// Where the motor is. Only for a layout that the app knows, otherwise nothing is claimed.
            function _place(index) {
                const motor = topView.visible ? _motor(index) : undefined
                if (!motor || motor.n === 0) {
                    return ""
                }
                const side = Math.abs(motor.x), ahead = Math.abs(motor.y)
                if (side < ahead * 0.27) {
                    return motor.y < 0 ? qsTr("Front") : qsTr("Rear")
                }
                if (ahead < side * 0.27) {
                    return motor.x < 0 ? qsTr("Left") : qsTr("Right")
                }
                return motor.y < 0 ? (motor.x < 0 ? qsTr("Front left") : qsTr("Front right"))
                                   : (motor.x < 0 ? qsTr("Rear left") : qsTr("Rear right"))
            }

            VehicleTopView {
                id:                     topView
                Layout.preferredWidth:  Math.min(Math.round(320 * _k), grid._beside ? Math.round(grid._width * 0.4) : grid._width)
                Layout.preferredHeight: Layout.preferredWidth
                Layout.alignment:       grid._beside ? Qt.AlignTop : Qt.AlignHCenter
                visible:                controller.vehicle.multiRotor
                vehicle:                controller.vehicle
                testLetters:            motorPage.userLetterMotorIndices
                turning:                motorPage._turning
            }

            ColumnLayout {
                Layout.fillWidth:   true
                Layout.alignment:   Qt.AlignTop
                spacing:            Math.round(12 * _k)

                ParamNote {
                    warning:    true
                    visible:    controller.vehicle.motorCount === -1
                    text:       qsTr("Warning: Unable to determine motor count")
                }

                RowLayout {
                    Layout.fillWidth:   true
                    spacing:            Math.round(14 * _k)

                    Text {
                        Layout.fillWidth:   true
                        text:               safetySwitch.on ? qsTr("Careful : Motors are enabled") : qsTr("Propellers are removed - Enable slider and motors")
                        color:              Theme.warning
                        wrapMode:           Text.WordWrap
                        font.family:        Theme.fontFamilyUi
                        font.pixelSize:     Math.round(16 * _k)
                        font.weight:        Font.DemiBold
                    }
                    ToggleButton {
                        id:                 safetySwitch
                        objectName:         "motorSafety"
                        Accessible.name:    qsTr("Propellers are removed - Enable slider and motors")
                        onClicked: {
                            on = !on
                            if (!on) {
                                throttle.value = 0
                            }
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth:   true
                    enabled:            safetySwitch.on
                    opacity:            enabled ? 1 : 0.45
                    spacing:            Math.round(14 * _k)

                    Text {
                        text:           qsTr("Throttle")
                        color:          Theme.textPrimary
                        font.family:    Theme.fontFamilyUi
                        font.pixelSize: Math.round(15 * _k)
                    }
                    StagedSlider {
                        id:                 throttle
                        objectName:         "motorThrottle"
                        Layout.fillWidth:   true
                        from:               0
                        to:                 100
                        stepSize:           1
                        value:              0
                        Accessible.name:    qsTr("Throttle")
                    }
                    Text {
                        Layout.preferredWidth:  Math.round(56 * _k)
                        horizontalAlignment:    Text.AlignRight
                        text:                   Math.round(throttle.value) + " %"
                        color:                  Theme.textPrimary
                        font.family:            Theme.fontFamilyUi
                        font.pixelSize:         Math.round(18 * _k)
                        font.weight:            Font.DemiBold
                    }
                }

                ParamNote {
                    text: qsTr("The motor turns while you hold its button, %1 s at most. Letting go stops it.").arg(_motorTimeoutSecs)
                }

                Flow {
                    Layout.fillWidth:   true
                    enabled:            safetySwitch.on
                    spacing:            Math.round(4 * _k)

                    Repeater {
                        model: grid._count
                        MotorButton {
                            required property int index
                            objectName: "motor" + motorIndexToString(index)
                            text:       motorIndexToString(index)
                            caption:    grid._place(index)
                            duration:   _motorTimeoutSecs * 1000
                            onHeld:     motorPage._start([index], Math.round(throttle.value))
                            onLetGo:    motorPage._stop(grid._count)
                        }
                    }
                    MotorButton {
                        objectName: "motorAll"
                        text:       "…"
                        caption:    motorPage.userLetterMotorIndices ? qsTr("One by one") : qsTr("All")
                        duration:   motorPage.userLetterMotorIndices ? grid._count * sequence.interval : _motorTimeoutSecs * 1000
                        onHeld:     motorPage._start(Array.from({ length: grid._count }, (_, i) => i), Math.round(throttle.value))
                        onLetGo:    motorPage._stop(grid._count)
                    }
                }

                // Always there, so that the page does not jump
                ParamNote {
                    objectName:             "motorStatus"
                    Layout.minimumHeight:   Math.round(40 * _k)
                    warning:                _testFailed
                    text:                   _testText !== "" ? _testText
                                            : safetySwitch.on && Math.round(throttle.value) === 0 ? qsTr("The throttle is at 0 %: the motors will not turn") : " "
                }

                // Works also with the switch off
                SettingButton {
                    objectName: "motorStop"
                    text:       qsTr("Stop")
                    onClicked:  motorPage._sendStop(grid._count)
                }

                ParamNote {
                    text: motorPage.userLetterMotorIndices
                          ? qsTr("The letters are the order of the test: A is the first motor clockwise from the nose. M1, M2 are the outputs. If another motor turns than the picture says, the wiring or the frame type is wrong.")
                          : qsTr("Make sure you remove all props.")
                }
            }
        }
    }

    // ---- The test

    /// Motors that were asked to turn, as they are named on the buttons
    property var    _turning:   []
    property var    _queue:     []
    property int    _percent:   0   ///< 0 while no button is held
    property int    _seconds:   _motorTimeoutSecs

    /// From a command until the vehicle has reported that it is disarmed again. Not Timer.running: a restart
    /// turns that off for a moment, and the closing page would let go of the button that is held.
    property bool   _testing:   false
    Timer {
        id:             testWindow
        interval:       _motorTimeoutSecs * 1000 + 1500
        onTriggered:    _testing = false
    }

    Timer {
        id:             sequence
        interval:       1500
        onTriggered:    motorPage._next()
    }
    Timer {
        id:             turnTimer
        interval:       _seconds * 1000
        onTriggered:    _turning = []
    }

    function _start(indexes, percent) {
        // A second button under another finger: ArduPilot would keep the first motor turning beside the second
        if (_percent > 0) {
            return
        }
        _testText = ""
        _testFailed = false
        if (percent === 0) {
            return  // the note says why nothing turns
        }
        _percent = percent
        // In a row each motor has to end by itself before the next one: ArduPilot does not stop it for the next
        _seconds = userLetterMotorIndices && indexes.length > 1 ? 1 : _motorTimeoutSecs
        if (userLetterMotorIndices) {
            _queue = indexes
            _next()
        } else {
            _announce(indexes.length > 1 ? qsTr("All motors") : qsTr("Motor %1").arg(motorIndexToString(indexes[0])), percent)
            indexes.forEach(index => _spin(index, percent))
            _turning = indexes.map(motorIndexToString)
            turnTimer.restart()
        }
    }
    function _next() {
        if (_queue.length === 0 || _testFailed) {
            _queue = []
            _turning = []
            return
        }
        const index = _queue[0]
        _queue = _queue.slice(1)
        _announce(qsTr("Motor %1").arg(motorIndexToString(index)), _percent)
        _spin(index, _percent)
        _turning = [motorIndexToString(index)]
        turnTimer.restart()
        if (_queue.length > 0) {
            sequence.restart()
        }
    }
    /// The button was let go
    function _stop(count) {
        if (_percent > 0) {
            _sendStop(count)
        }
    }
    function _sendStop(count) {
        sequence.stop()
        turnTimer.stop()
        _queue = []
        _turning = []
        _percent = 0
        // A refusal stays on the screen: the answer to the stop would take its place
        if (!_testFailed) {
            _announce(qsTr("All motors"), 0)
        }
        // ArduPilot has one test, so one stop ends it. The next ones would start a new test of nothing.
        for (let i = 0; i < (userLetterMotorIndices ? 1 : count); i++) {
            _spin(i, 0)
        }
    }

    // ---- What the vehicle answered

    readonly property int _cmdMotorTest: 209   // MAV_CMD_DO_MOTOR_TEST
    property string _testText:      ""
    property bool   _testFailed:    false
    property string _testName:      ""
    property int    _testPercent:   0

    Connections {
        target: controller.vehicle
        function onMavCommandResult(vehicleId, targetComponent, command, ackResult, failureCode) {
            if (command !== _cmdMotorTest || _testName === "") {
                return
            }
            const accepted = ackResult === 0 && failureCode === 0
            // Several motors answer one by one: a refusal of one of them must stay on the screen
            if (accepted && _testFailed) {
                return
            }
            _testFailed = !accepted
            _testText = failureCode !== 0 ? qsTr("%1: the vehicle did not answer").arg(_testName)
                      : !accepted ? qsTr("%1: the vehicle refused the test. Its message is in the status menu").arg(_testName)
                      : _testPercent === 0 ? qsTr("Stop: the vehicle accepted")
                      : qsTr("%1, %2 %: the vehicle accepted, %3 s").arg(_testName).arg(_testPercent).arg(_seconds)
            if (_testFailed) {
                _turning = []
            }
            testTimer.restart()
        }
    }
    Timer {
        id:             testTimer
        interval:       8000
        onTriggered:    _testText = ""
    }

    function _announce(name, percent) {
        _testName = name
        _testPercent = percent
        _testFailed = false
        _testText = percent === 0 ? qsTr("Stop: sent, waiting for the answer") : qsTr("%1, %2 %: sent, waiting for the answer").arg(name).arg(percent)
        testTimer.restart()
    }

    function _spin(index, percent) {
        _testing = true
        testWindow.restart()
        controller.vehicle.motorTest(index + 1, percent, percent === 0 ? 0 : _seconds, true)
    }
}
