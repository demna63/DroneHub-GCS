import QtQuick

import QGroundControl
import QGroundControl.Controls

import Custom

/// Value of one channel as a mark on its range, with the number beside it
Item {
    id: control

    enum Mode {
        RawValue,       // Display raw channel value
        MappedValue     // Channel goes through a mapping process and can be reversed
    }

    required property int   channelValueMin
    required property int   channelValueMax
    required property int   mode                ///< Mode of display using Mode enum values

    property bool   channelMapped:      false
    property int    channelValue:       (channelValueMin + channelValueMax) / 2
    property int    deadbandValue:      0
    property bool   deadbandEnabled:    false
    property string valueText:          ""      ///< empty until the first value comes

    readonly property real _k:          ScreenTools.defaultFontPixelHeight / 16
    readonly property bool _mapped:     mode === RemoteControlChannelValueDisplay.RawValue || channelMapped
    readonly property real _span:       Math.max(1, channelValueMax - channelValueMin)
    readonly property real _position:   Math.max(0, Math.min(1, (channelValue - channelValueMin) / _span))

    implicitHeight: Math.round(24 * _k)
    implicitWidth:  Math.round(160 * _k)

    Text {
        id:                     number
        anchors.right:          parent.right
        anchors.verticalCenter: parent.verticalCenter
        width:                  Math.round(58 * control._k)
        horizontalAlignment:    Text.AlignRight
        text:                   control.valueText === "" ? "–" : control.valueText
        color:                  Theme.textPrimary
        font.family:            Theme.fontFamilyUi
        font.pixelSize:         Math.round(15 * control._k)
        font.features:          ({ "tnum": 1 })
    }

    Item {
        id:             track
        anchors.left:   parent.left
        anchors.right:  number.left
        height:         parent.height
        readonly property real _mark: Math.round(14 * control._k)
        readonly property real _usable: width - _mark

        Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            width:                  parent.width
            height:                 Math.round(4 * control._k)
            radius:                 height / 2
            color:                  Theme.fieldEdge
            visible:                control._mapped
        }
        Rectangle {
            objectName:         "deadband"
            anchors.centerIn:   parent
            width:              Math.min(1, control.deadbandValue * 2 / control._span) * track._usable
            height:             Math.round(12 * control._k)
            radius:             Math.round(4 * control._k)
            color:              Theme.fieldHover
            visible:            control._mapped && control.deadbandEnabled && control.deadbandValue > 0
        }
        Rectangle {
            anchors.centerIn:   parent
            width:              1
            height:             Math.round(12 * control._k)
            color:              Theme.scaleFill
            visible:            control._mapped
        }
        Rectangle {
            objectName:             "mark"
            anchors.verticalCenter: parent.verticalCenter
            x:                      control._position * track._usable
            width:                  track._mark
            height:                 width
            radius:                 width / 2
            color:                  Theme.textPrimary
            // Without a value the mark would claim the middle
            visible:                control._mapped && control.valueText !== ""
        }
        Text {
            anchors.verticalCenter: parent.verticalCenter
            width:                  parent.width
            visible:                !control._mapped
            text:                   qsTr("Not Mapped")
            elide:                  Text.ElideRight
            color:                  Theme.textOnGlassQuiet
            font.family:            Theme.fontFamilyUi
            font.pixelSize:         Math.round(14 * control._k)
        }
    }
}
