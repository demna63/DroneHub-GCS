import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls
import QGroundControl.VehicleSetup

import Custom

/// Sticks, channels and calibration, for a transmitter and for a joystick
ColumnLayout {
    id: root

    required property var controller
    property Component additionalSetupComponent
    property Component additionalMonitorComponent

    // The controllers write into these: the text and the enabled state
    property alias statusText:      statusText
    property alias cancelButton:    cancelButton
    property alias nextButton:      nextButton

    property bool useDeadband: false

    readonly property real _k:          ScreenTools.defaultFontPixelHeight / 16
    readonly property bool _wide:       width > Math.round(580 * _k)
    readonly property bool _receiving:  controller.channelCount > 0

    /// Functions of the sticks in the chosen mode: [left across, left along, right across, right along]
    readonly property var _functions: {
        switch (controller.transmitterMode) {
        case 1:     return ["yaw", "pitch", "roll", "throttle"]
        case 3:     return ["roll", "pitch", "yaw", "throttle"]
        case 4:     return ["roll", "throttle", "yaw", "pitch"]
        default:    return ["yaw", "throttle", "roll", "pitch"]
        }
    }
    readonly property var _names: ({ roll: qsTr("Roll"), pitch: qsTr("Pitch"), yaw: qsTr("Yaw"), throttle: qsTr("Throttle") })

    /// Between calibrations the real sticks, during one where to move them. From -1 to 1, up and right positive.
    readonly property var _stickPositions: {
        if (controller.calibrating) {
            return controller.stickDisplayPositions
        }
        const middle = (controller.channelValueMin + controller.channelValueMax) / 2
        const half = Math.max(1, (controller.channelValueMax - controller.channelValueMin) / 2)
        const position = (mapped, value) => mapped && _receiving ? Math.max(-1, Math.min(1, (value - middle) / half)) : 0
        const values = {
            roll:       position(controller.rollChannelMapped, controller.adjustedRollChannelValue),
            pitch:      position(controller.pitchChannelMapped, controller.adjustedPitchChannelValue),
            yaw:        position(controller.yawChannelMapped, controller.adjustedYawChannelValue),
            throttle:   position(controller.throttleChannelMapped, controller.adjustedThrottleChannelValue)
        }
        return _functions.map(name => values[name])
    }

    spacing: Math.round(18 * _k)

    component Heading: Text {
        Layout.fillWidth:   true
        wrapMode:           Text.WordWrap
        color:              Theme.textPrimary
        font.family:        Theme.fontFamilyUi
        font.pixelSize:     Math.round(17 * root._k)
        font.weight:        Font.DemiBold
    }
    component Axes: ColumnLayout {
        id: axes
        property var    model
        property string title
        Layout.fillWidth:   true
        spacing:            Math.round(6 * root._k)
        Heading { text: axes.title }
        Repeater {
            model: axes.model
            RowLayout {
                required property var modelData
                Layout.fillWidth:   true
                visible:            modelData.shown
                spacing:            Math.round(12 * root._k)
                Text {
                    Layout.preferredWidth:  Math.round(86 * root._k)
                    text:                   modelData.name
                    color:                  Theme.textOnGlass
                    font.family:            Theme.fontFamilyUi
                    font.pixelSize:         Math.round(15 * root._k)
                }
                RemoteControlChannelValueDisplay {
                    Layout.fillWidth:   true
                    mode:               RemoteControlChannelValueDisplay.MappedValue
                    channelValueMin:    root.controller.channelValueMin
                    channelValueMax:    root.controller.channelValueMax
                    channelMapped:      modelData.mapped
                    channelValue:       modelData.value
                    deadbandValue:      modelData.deadband
                    deadbandEnabled:    root.useDeadband
                    valueText:          modelData.mapped && root._receiving ? modelData.value : ""
                }
            }
        }
    }

    GridLayout {
        Layout.fillWidth:   true
        // The joystick page takes its width from here
        Layout.preferredWidth: root.controller.joystickMode ? Math.round(720 * root._k) : -1
        columns:            root._wide ? 2 : 1
        columnSpacing:      Math.round(28 * root._k)
        rowSpacing:         Math.round(16 * root._k)

        RowLayout {
            id: sticks
            readonly property real _size: Math.min(Math.round(148 * root._k), Math.floor((root.width * (root._wide ? 0.48 : 1) - spacing) / 2))
            Layout.alignment:   root._wide ? Qt.AlignTop : Qt.AlignHCenter
            spacing:            Math.round(20 * root._k)

            StickPad {
                objectName:             "leftStick"
                Layout.preferredWidth:  sticks._size
                Layout.alignment:       Qt.AlignTop
                target:                 root.controller.calibrating
                live:                   root._receiving
                across:                 root._stickPositions[0]
                along:                  root._stickPositions[1]
                // An extra axis has one stick, which is not one of the two
                acrossName:             root.controller.singleStickDisplay ? "" : root._names[root._functions[0]]
                alongName:              root.controller.singleStickDisplay ? "" : root._names[root._functions[1]]
            }
            StickPad {
                objectName:             "rightStick"
                Layout.preferredWidth:  sticks._size
                Layout.alignment:       Qt.AlignTop
                visible:                !root.controller.singleStickDisplay
                target:                 root.controller.calibrating
                live:                   root._receiving
                across:                 root._stickPositions[2]
                along:                  root._stickPositions[3]
                acrossName:             root._names[root._functions[2]]
                alongName:              root._names[root._functions[3]]
            }
        }

        ColumnLayout {
            Layout.fillWidth:   true
            Layout.alignment:   Qt.AlignTop
            spacing:            Math.round(14 * root._k)

            Text {
                id:                 statusText
                objectName:         "calibrationStep"
                Layout.fillWidth:   true
                visible:            text !== ""
                wrapMode:           Text.WordWrap
                color:              Theme.textPrimary
                font.family:        Theme.fontFamilyUi
                font.pixelSize:     Math.round(17 * root._k)
                lineHeight:         1.15
            }
            ParamNote {
                objectName: "radioNote"
                visible:    !root.controller.calibrating
                warning:    !root._receiving && !root.controller.joystickMode
                text:       warning ? qsTr("Please turn on RC transmitter.")
                                    : qsTr("Move the sticks and see which channel moves.")
            }

            Flow {
                Layout.fillWidth:   true
                spacing:            Math.round(8 * root._k)

                SettingButton {
                    id:         nextButton
                    objectName: "calibrationNext"
                    text:       qsTr("Calibrate")
                    onClicked:  root._next()
                }
                SettingButton {
                    text:       qsTr("One-Sided")
                    visible:    root.controller.oneSidedButtonVisible
                    onClicked:  root.controller.oneSidedButtonClicked()
                }
                SettingButton {
                    id:         cancelButton
                    objectName: "calibrationCancel"
                    text:       qsTr("Cancel")
                    visible:    root.controller.calibrating
                    onClicked:  root.controller.cancelButtonClicked()
                }
            }

            GridLayout {
                Layout.fillWidth:   true
                columns:            parent.width > Math.round(300 * root._k) ? 2 : 1
                enabled:            !root.controller.calibrating
                columnSpacing:      Math.round(14 * root._k)
                rowSpacing:         Math.round(6 * root._k)
                Text {
                    Layout.fillWidth:   true
                    text:               qsTr("Transmitter mode")
                    opacity:            enabled ? 1 : 0.45
                    wrapMode:           Text.WordWrap
                    color:              Theme.textPrimary
                    font.family:        Theme.fontFamilyUi
                    font.pixelSize:     Math.round(15 * root._k)
                }
                SegmentSwitch {
                    objectName: "transmitterMode"
                    readonly property var _modes: [ qsTr("Mode 1"), qsTr("Mode 2"), qsTr("Mode 3"), qsTr("Mode 4") ]
                    options:    ["1", "2", "3", "4"]
                    nameOf:     index => _modes[index]
                    current:    root.controller.transmitterMode - 1
                    onChosen:   index => root.controller.transmitterMode = index + 1
                }
            }
            RowLayout {
                Layout.fillWidth:   true
                visible:            !root.controller.joystickMode
                enabled:            !root.controller.calibrating
                spacing:            Math.round(14 * root._k)
                Text {
                    Layout.fillWidth:   true
                    text:               qsTr("Centered Throttle")
                    opacity:            enabled ? 1 : 0.45
                    wrapMode:           Text.WordWrap
                    color:              Theme.textPrimary
                    font.family:        Theme.fontFamilyUi
                    font.pixelSize:     Math.round(15 * root._k)
                }
                ToggleButton {
                    objectName:         "centeredThrottle"
                    on:                 root.controller.centeredThrottle
                    Accessible.name:    qsTr("Centered Throttle")
                    onClicked:          root.controller.centeredThrottle = !root.controller.centeredThrottle
                }
            }
        }
    }

    Axes {
        title: qsTr("Attitude Controls")
        model: [
            { shown: true, name: qsTr("Roll"),     mapped: controller.rollChannelMapped,     value: controller.adjustedRollChannelValue,     deadband: controller.rollDeadband },
            { shown: true, name: qsTr("Pitch"),    mapped: controller.pitchChannelMapped,    value: controller.adjustedPitchChannelValue,    deadband: controller.pitchDeadband },
            { shown: true, name: qsTr("Throttle"), mapped: controller.throttleChannelMapped, value: controller.adjustedThrottleChannelValue, deadband: controller.throttleDeadband },
            { shown: true, name: qsTr("Yaw"),      mapped: controller.yawChannelMapped,      value: controller.adjustedYawChannelValue,      deadband: controller.yawDeadband }
        ]
    }
    Axes {
        title:      qsTr("Aux Extensions")
        visible:    controller.pitchExtensionEnabled || controller.rollExtensionEnabled
        model: [
            { shown: controller.pitchExtensionEnabled, name: qsTr("Pitch"), mapped: controller.pitchExtensionChannelMapped, value: controller.adjustedPitchExtensionChannelValue, deadband: controller.pitchExtensionDeadband },
            { shown: controller.rollExtensionEnabled,  name: qsTr("Roll"),  mapped: controller.rollExtensionChannelMapped,  value: controller.adjustedRollExtensionChannelValue,  deadband: controller.rollExtensionDeadband }
        ]
    }
    Axes {
        title:      qsTr("Additional Axes")
        visible:    model.some(axis => axis.shown)
        model: [
            { shown: controller.additionalAxis1Enabled, name: qsTr("Aux 1"), mapped: controller.additionalAxis1ChannelMapped, value: controller.adjustedAdditionalAxis1ChannelValue, deadband: controller.additionalAxis1Deadband },
            { shown: controller.additionalAxis2Enabled, name: qsTr("Aux 2"), mapped: controller.additionalAxis2ChannelMapped, value: controller.adjustedAdditionalAxis2ChannelValue, deadband: controller.additionalAxis2Deadband },
            { shown: controller.additionalAxis3Enabled, name: qsTr("Aux 3"), mapped: controller.additionalAxis3ChannelMapped, value: controller.adjustedAdditionalAxis3ChannelValue, deadband: controller.additionalAxis3Deadband },
            { shown: controller.additionalAxis4Enabled, name: qsTr("Aux 4"), mapped: controller.additionalAxis4ChannelMapped, value: controller.adjustedAdditionalAxis4ChannelValue, deadband: controller.additionalAxis4Deadband },
            { shown: controller.additionalAxis5Enabled, name: qsTr("Aux 5"), mapped: controller.additionalAxis5ChannelMapped, value: controller.adjustedAdditionalAxis5ChannelValue, deadband: controller.additionalAxis5Deadband },
            { shown: controller.additionalAxis6Enabled, name: qsTr("Aux 6"), mapped: controller.additionalAxis6ChannelMapped, value: controller.adjustedAdditionalAxis6ChannelValue, deadband: controller.additionalAxis6Deadband }
        ]
    }

    RemoteControlChannelMonitor {
        id:                 channelMonitor
        Layout.fillWidth:   true
        visible:            root._receiving
        twoColumn:          root._wide
        channelCount:       controller.channelCount
        channelValueMin:    controller.channelValueMin
        channelValueMax:    controller.channelValueMax

        Connections {
            target: controller
            function onRawChannelValueChanged(channel, value) { channelMonitor.rawChannelValueChanged(channel, value) }
        }
    }
    Loader {
        Layout.fillWidth:   true
        visible:            item !== null
        sourceComponent:    root.additionalMonitorComponent
    }
    Loader {
        Layout.fillWidth:   true
        visible:            item !== null
        sourceComponent:    root.additionalSetupComponent
    }

    function _next() {
        // By the state, not by the text of the button: the controller writes that text from its own translation
        if (!controller.calibrating) {
            if (controller.channelCount < controller.minChannelCount) {
                if (controller.joystickMode) {
                    QGroundControl.showMessageDialog(root, qsTr("Joystick Not Ready"),
                                                     qsTr("%1 axes or more are needed to fly. Joystick is reporting %2 axes.").arg(controller.minChannelCount).arg(controller.channelCount))
                } else {
                    QGroundControl.showMessageDialog(root, qsTr("Not Ready"),
                                                     controller.channelCount === 0 ? qsTr("Please turn on RC transmitter.")
                                                                                   : qsTr("%1 channels or more are needed to fly.").arg(controller.minChannelCount))
                }
                return
            }
            if (!controller.joystickMode) {
                QGroundControl.showMessageDialog(root, qsTr("Zero Trims"),
                                                 qsTr("Before calibrating you should zero all your trims and subtrims. Click Ok to start Calibration.\n\n%1").arg(
                                                     QGroundControl.multiVehicleManager.activeVehicle.px4Firmware ? "" : qsTr("Please ensure all motor power is disconnected AND all props are removed from the vehicle.")),
                                                 Dialog.Ok,
                                                 function() { controller.nextButtonClicked() })
                return
            }
        }
        controller.nextButtonClicked()
    }
}
