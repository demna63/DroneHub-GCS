import QtQuick
import QtQuick.Shapes

import QGroundControl
import QGroundControl.Controls

/// Two flights after one another and, under them, what of it is in the log and in which file.
Item {
    id: root

    property bool   recording:  true    ///< some storage is on
    property bool   always:     false   ///< also before arming and between the flights
    property bool   splits:     false   ///< a new file after each disarming
    property bool   staged:     false   ///< waits to be written

    readonly property real _k:      ScreenTools.defaultFontPixelHeight / 16
    readonly property real _ground: Math.round(72 * _k)
    readonly property real _barY:   _ground + Math.round(14 * _k)
    /// Flights, as parts of the width
    readonly property var  _flights: [[0.16, 0.46], [0.60, 0.90]]
    /// Bars, and the files they belong to
    readonly property var  _bars:   !recording ? [] : !always ? _flights : splits ? [[0.02, 0.455], [0.465, 0.895], [0.905, 0.98]] : [[0.02, 0.98]]
    readonly property var  _files:  !recording ? [] : splits ? _bars : [[_bars[0][0], _bars[_bars.length - 1][1]]]

    implicitHeight: Math.round(122 * _k)

    Rectangle {
        y:      root._ground
        width:  parent.width
        height: Math.max(1, Math.round(root._k))
        color:  Theme.scaleTick
    }
    Repeater {
        model: root._flights
        Item {
            id: flight
            required property int index
            required property var modelData
            x:      root.width * modelData[0]
            width:  root.width * (modelData[1] - modelData[0])
            height: root._ground

            Shape {
                anchors.fill:           parent
                preferredRendererType:  Shape.CurveRenderer
                ShapePath {
                    strokeColor:    Theme.textOnGlass
                    strokeWidth:    2 * root._k
                    fillColor:      "transparent"
                    capStyle:       ShapePath.RoundCap
                    startX:         0
                    startY:         root._ground
                    PathCubic {
                        x:          flight.width * 0.3;     y:          26 * root._k
                        control1X:  flight.width * 0.1;     control1Y:  root._ground
                        control2X:  flight.width * 0.12;    control2Y:  26 * root._k
                    }
                    PathCubic {
                        x:          flight.width * 0.7;     y:          32 * root._k
                        control1X:  flight.width * 0.45;    control1Y:  26 * root._k
                        control2X:  flight.width * 0.55;    control2Y:  32 * root._k
                    }
                    PathCubic {
                        x:          flight.width;           y:          root._ground
                        control1X:  flight.width * 0.88;    control1Y:  32 * root._k
                        control2X:  flight.width * 0.9;     control2Y:  root._ground
                    }
                }
            }
            Text {
                anchors.horizontalCenter:   parent.horizontalCenter
                text:                       qsTr("Flight %1").arg(flight.index + 1)
                color:                      Theme.textOnGlassQuiet
                font.family:                Theme.fontFamilyUi
                font.pixelSize:             Math.round(13 * root._k)
            }
        }
    }
    Repeater {
        model: root._bars
        Rectangle {
            required property var modelData
            x:      Math.round(root.width * modelData[0])
            y:      root._barY
            width:  Math.round(root.width * (modelData[1] - modelData[0]))
            height: Math.round(6 * root._k)
            radius: height / 2
            color:  root.staged ? Theme.telemetryAccent : Theme.textPrimary
        }
    }
    Repeater {
        model: root._files
        Text {
            required property int index
            required property var modelData
            readonly property real _centre: root.width * (modelData[0] + modelData[1]) / 2
            x:              Math.round(Math.max(0, Math.min(root.width - width, _centre - width / 2)))
            y:              root._barY + Math.round(12 * root._k)
            text:           root._files.length > 1 ? qsTr("File %1").arg(index + 1) : qsTr("One file")
            color:          root.staged ? Theme.telemetryAccent : Theme.textOnGlass
            font.family:    Theme.fontFamilyUi
            font.pixelSize: Math.round(13 * root._k)
        }
    }
    Text {
        anchors.horizontalCenter:   parent.horizontalCenter
        y:                          root._barY
        visible:                    !root.recording
        text:                       qsTr("Nothing is written")
        color:                      Theme.warning
        font.family:                Theme.fontFamilyUi
        font.pixelSize:             Math.round(14 * root._k)
    }
}
