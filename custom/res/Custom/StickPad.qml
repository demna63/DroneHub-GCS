import QtQuick
import QtQuick.Shapes

import QGroundControl
import QGroundControl.Controls

/// One stick of the transmitter, seen from above.
Item {
    id: root

    property real   across:         0       ///< -1 left, 1 right
    property real   along:          0       ///< -1 down, 1 up
    property bool   live:           true    ///< a value comes; otherwise no stick is drawn
    /// The position shows where the pilot has to move the stick, not where it is
    property bool   target:         false
    property string acrossName
    property string alongName

    readonly property real _k:      ScreenTools.defaultFontPixelHeight / 16
    readonly property real _reach:  pad.width / 2 - Math.round(20 * _k)
    readonly property color _tint:  target ? Theme.telemetryAccent : Theme.textPrimary

    implicitWidth:  Math.round(148 * _k)
    implicitHeight: names.y + names.height

    Rectangle {
        id:             pad
        width:          parent.width
        height:         width
        radius:         Math.round(28 * root._k)
        color:          Theme.fieldFill
        border.width:   1
        border.color:   Theme.switchOffEdge

        Rectangle { anchors.centerIn: parent; width: 1; height: root._reach * 2; color: Theme.fieldEdge }
        Rectangle { anchors.centerIn: parent; height: 1; width: root._reach * 2; color: Theme.fieldEdge }

        Shape {
            anchors.fill:           parent
            visible:                root.live
            preferredRendererType:  Shape.CurveRenderer
            ShapePath {
                strokeColor:    root._tint
                strokeWidth:    Math.max(2, 3 * root._k)
                fillColor:      "transparent"
                capStyle:       ShapePath.RoundCap
                startX:         pad.width / 2
                startY:         pad.height / 2
                PathLine { x: knob.x + knob.width / 2; y: knob.y + knob.height / 2 }
            }
        }
        Rectangle {
            id:             knob
            x:              (pad.width - width) / 2 + root._reach * root.across
            y:              (pad.height - height) / 2 - root._reach * root.along
            width:          Math.round(26 * root._k)
            height:         width
            radius:         width / 2
            visible:        root.live
            color:          root._tint
            Behavior on x { enabled: root.target; NumberAnimation { duration: 250; easing.type: Easing.OutCubic } }
            Behavior on y { enabled: root.target; NumberAnimation { duration: 250; easing.type: Easing.OutCubic } }
        }
    }

    component Axis: Row {
        id: axis
        property bool   upright: false
        property string name
        spacing: Math.round(7 * root._k)
        visible: name !== ""
        Shape {
            width:                  Math.round(14 * root._k)
            height:                 width
            anchors.verticalCenter: parent.verticalCenter
            rotation:               axis.upright ? 90 : 0
            preferredRendererType:  Shape.CurveRenderer
            ShapePath {
                strokeColor:    Theme.textOnGlass
                strokeWidth:    Math.max(1, 1.5 * root._k)
                fillColor:      "transparent"
                capStyle:       ShapePath.RoundCap
                joinStyle:      ShapePath.RoundJoin
                scale:          Qt.size(root._k, root._k)
                PathSvg { path: "M1 7H13M4 4L1 7L4 10M10 4L13 7L10 10" }
            }
        }
        Text {
            text:           axis.name
            color:          Theme.textOnGlass
            font.family:    Theme.fontFamilyUi
            font.pixelSize: Math.round(14 * root._k)
        }
    }
    Column {
        id:                         names
        anchors.top:                pad.bottom
        anchors.topMargin:          Math.round(8 * root._k)
        anchors.horizontalCenter:   pad.horizontalCenter
        spacing:                    Math.round(2 * root._k)
        Axis { upright: true; name: root.alongName }
        Axis { name: root.acrossName }
    }
}
