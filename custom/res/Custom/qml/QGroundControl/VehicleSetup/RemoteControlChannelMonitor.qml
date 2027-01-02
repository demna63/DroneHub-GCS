import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls
import QGroundControl.VehicleSetup

import Custom

/// All channels as they come, for a transmitter and for a joystick. The number of a channel that moves lights up.
ColumnLayout {
    id: control

    required property int channelCount
    required property int channelValueMin
    required property int channelValueMax
    property bool twoColumn: false

    readonly property real _k: ScreenTools.defaultFontPixelHeight / 16

    /// Should be called by consumers whenever a raw channel value changes
    function rawChannelValueChanged(channel, channelValue) {
        const row = repeater.itemAt(channel)
        if (row) {
            row.take(channelValue)
        }
    }

    spacing: Math.round(8 * _k)

    Text {
        Layout.fillWidth:   true
        text:               qsTr("Raw Channel Monitor")
        wrapMode:           Text.WordWrap
        color:              Theme.textPrimary
        font.family:        Theme.fontFamilyUi
        font.pixelSize:     Math.round(17 * control._k)
        font.weight:        Font.DemiBold
    }

    GridLayout {
        Layout.fillWidth:   true
        flow:               GridLayout.TopToBottom
        rows:               Math.max(1, control.twoColumn ? Math.ceil(control.channelCount / 2) : control.channelCount)
        columnSpacing:      Math.round(32 * control._k)
        rowSpacing:         Math.round(4 * control._k)
        uniformCellWidths:  true

        Repeater {
            id:     repeater
            model:  control.channelCount

            RowLayout {
                id: row
                required property int index
                property bool   moving: false
                property var    _rest:  undefined   ///< value from which a movement is measured

                function take(value) {
                    bar.channelValue = Math.min(Math.max(value, control.channelValueMin), control.channelValueMax)
                    bar.valueText = value
                    if (_rest === undefined) {
                        _rest = value
                    } else if (Math.abs(value - _rest) > (control.channelValueMax - control.channelValueMin) * 0.04) {
                        _rest = value
                        moving = true
                        calm.restart()
                    }
                }

                objectName:         "channel" + (index + 1)
                Layout.fillWidth:   true
                spacing:            Math.round(12 * control._k)

                Timer {
                    id:             calm
                    interval:       900
                    onTriggered:    row.moving = false
                }
                Rectangle {
                    implicitWidth:  Math.round(26 * control._k)
                    implicitHeight: Math.round(24 * control._k)
                    radius:         Math.round(8 * control._k)
                    color:          row.moving ? Theme.textPrimary : "transparent"
                    Text {
                        anchors.centerIn:   parent
                        text:               row.index + 1
                        color:              row.moving ? Theme.bgBase : Theme.textOnGlass
                        font.family:        Theme.fontFamilyUi
                        font.pixelSize:     Math.round(14 * control._k)
                        font.weight:        Font.DemiBold
                    }
                }
                RemoteControlChannelValueDisplay {
                    id:                 bar
                    Layout.fillWidth:   true
                    mode:               RemoteControlChannelValueDisplay.RawValue
                    channelValueMin:    control.channelValueMin
                    channelValueMax:    control.channelValueMax
                }
            }
        }
    }
}
