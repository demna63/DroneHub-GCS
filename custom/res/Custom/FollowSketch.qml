import QtQuick
import QtQuick.Shapes

import QGroundControl
import QGroundControl.Controls

/// Where the vehicle keeps while it follows the ground station: from above, the way of the station is up, and its height from the side.
/// A press or a drag on the circle asks for another angle. White is what the vehicle has, teal what waits to be written.
Item {
    id: root

    property bool   placed:         true    ///< there is an offset; otherwise it keeps the place it had when it began to follow
    property real   distance:       0       ///< metres
    property real   angle:          0       ///< degrees clockwise from the way of the station
    property real   altitude:       0       ///< metres above home
    property string distanceText
    property string altitudeText
    property bool   placeStaged:    false
    property bool   altitudeStaged: false
    property bool   showAltitude:   true
    /// The vehicle looks at the station
    property bool   facing:         false
    /// The station is not followed from further than this, 0 for no limit
    property bool   tooFar:         false
    property bool   interactive:    true
    signal angleChosen(real angle)

    readonly property real _k:      ScreenTools.defaultFontPixelHeight / 16
    readonly property bool _side:   showAltitude && placed && width > 480 * _k
    readonly property real _radius: Math.round(Math.min(96 * _k, width / 2 - 24 * _k))
    readonly property real _cx:     _side ? Math.round(width * 0.36) : Math.round(width / 2)
    readonly property real _cy:     Math.round(34 * _k) + _radius
    /// Metres of the outer circle
    readonly property real _scale:  [5, 10, 20, 50, 100, 200, 500, 1000].find(metres => metres >= distance) ?? distance
    readonly property real _at:     Math.max(30 * _k, _radius * Math.min(1, distance / _scale))
    readonly property real _vx:     _cx + Math.sin(angle * Math.PI / 180) * _at
    readonly property real _vy:     _cy - Math.cos(angle * Math.PI / 180) * _at
    readonly property color _placeColor: tooFar ? Theme.warning : placeStaged ? Theme.telemetryAccent : Theme.textPrimary
    readonly property color _heightColor: altitudeStaged ? Theme.telemetryAccent : Theme.textPrimary

    implicitHeight: _cy + _radius + Math.round(30 * _k)

    component Label: Text {
        color:          Theme.textOnGlass
        font.family:    Theme.fontFamilyUi
        font.pixelSize: Math.round(13 * root._k)
    }
    /// Arrow head that points up
    component Nose: Shape {
        id: nose
        property color color: Theme.textPrimary
        width:                  Math.round(20 * root._k)
        height:                 Math.round(22 * root._k)
        preferredRendererType:  Shape.CurveRenderer
        ShapePath {
            fillColor:      nose.color
            strokeWidth:    -1
            startX:         nose.width / 2
            startY:         0
            PathLine { x: nose.width; y: nose.height }
            PathLine { x: nose.width / 2; y: nose.height * 0.76 }
            PathLine { x: 0; y: nose.height }
        }
    }

    Repeater {
        model: root.placed ? [1, 0.5] : [1]
        Rectangle {
            required property real modelData
            width:          Math.round(root._radius * 2 * modelData)
            height:         width
            radius:         width / 2
            x:              root._cx - width / 2
            y:              root._cy - height / 2
            color:          "transparent"
            border.width:   Math.max(1, Math.round(root._k))
            border.color:   Theme.scaleTick
        }
    }

    // ---- the way of the station
    Rectangle {
        x:      root._cx - width / 2
        y:      root._cy - root._radius
        width:  Math.max(1, Math.round(1.5 * root._k))
        height: root._radius
        color:  Theme.scaleTick
    }
    Label {
        x:      Math.round(Math.max(0, root._cx - width / 2))
        y:      root._cy - root._radius - height - Math.round(8 * root._k)
        text:   qsTr("Way of the ground station")
    }
    Nose {
        x:      root._cx - width / 2
        y:      root._cy - height / 2
        color:  Theme.textOnGlass
    }

    // ---- the vehicle
    Shape {
        anchors.fill:           parent
        visible:                root.placed
        preferredRendererType:  Shape.CurveRenderer
        ShapePath {
            strokeColor:    root._placeColor
            strokeWidth:    1.5 * root._k
            strokeStyle:    ShapePath.DashLine
            dashPattern:    [4, 3]
            fillColor:      "transparent"
            startX:         root._cx
            startY:         root._cy
            PathLine { x: root._vx; y: root._vy }
        }
    }
    Rectangle {
        visible:        root.placed
        x:              root._vx - width / 2
        y:              root._vy - height / 2
        width:          Math.round(36 * root._k)
        height:         width
        radius:         width / 2
        color:          Theme.knobFill
        border.width:   Math.max(2, Math.round(2 * root._k))
        border.color:   root._placeColor
        Nose {
            anchors.centerIn:   parent
            scale:              0.8
            rotation:           root.facing ? root.angle + 180 : 0
            color:              root._placeColor
        }
    }
    Label {
        visible:        root.placed
        // Beside the vehicle, on the side away from the station
        x:              Math.round(Math.max(0, Math.min(root.width - width, root._vx >= root._cx ? root._vx + 24 * root._k : root._vx - width - 24 * root._k)))
        y:              Math.round(root._vy - height / 2)
        text:           root.distanceText
        color:          root._placeColor
        font.weight:    Font.DemiBold
    }
    Label {
        visible:                    !root.placed
        anchors.horizontalCenter:   parent.left
        anchors.horizontalCenterOffset: root._cx
        y:                          root._cy + Math.round(20 * root._k)
        width:                      root._radius * 1.5
        horizontalAlignment:        Text.AlignHCenter
        wrapMode:                   Text.WordWrap
        text:                       qsTr("Keeps the place where it began to follow")
    }

    MouseArea {
        objectName:         "followSketch_area"
        x:                  root._cx - width / 2
        y:                  root._cy - height / 2
        width:              root._radius * 2 + Math.round(36 * root._k)
        height:             width
        enabled:            root.placed && root.interactive
        preventStealing:    true
        cursorShape:        Qt.PointingHandCursor
        onPressed:          (mouse) => _choose(mouse)
        onPositionChanged:  (mouse) => _choose(mouse)
        function _choose(mouse) {
            const x = mouse.x - width / 2, y = height / 2 - mouse.y
            // On the station itself there is no direction
            if (Math.hypot(x, y) > 12 * root._k) {
                root.angleChosen((Math.round(Math.atan2(x, y) * 180 / Math.PI) + 360) % 360)
            }
        }
    }

    // ---- height, from the side
    Item {
        id: side
        visible:    root._side
        x:          Math.round(root.width * 0.76)
        y:          root._cy - root._radius
        width:      Math.round(110 * root._k)
        height:     root._radius * 2

        readonly property real _top: root.altitude > 0 ? Math.round(20 * root._k) : height - Math.round(20 * root._k)

        Rectangle {
            y:      parent.height
            width:  parent.width
            height: Math.max(1, Math.round(root._k))
            color:  Theme.scaleTick
        }
        Rectangle {
            x:      parent.width / 2 - width / 2
            y:      side._top
            width:  Math.max(1, Math.round(1.5 * root._k))
            height: parent.height - y
            color:  root._heightColor
        }
        Rectangle {
            x:      parent.width / 2 - width / 2
            y:      side._top - height / 2
            width:  Math.round(40 * root._k)
            height: Math.round(7 * root._k)
            radius: height / 2
            color:  root._heightColor
        }
        Label {
            x:              parent.width / 2 + Math.round(10 * root._k)
            y:              (side._top + parent.height) / 2 - height / 2
            text:           root.altitudeText
            color:          root._heightColor
            font.weight:    Font.DemiBold
        }
        Label {
            anchors.horizontalCenter:   parent.horizontalCenter
            y:                          parent.height + Math.round(7 * root._k)
            text:                       qsTr("Height of Home")
        }
    }
}
