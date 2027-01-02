import QtQuick
import QtQuick.Controls
import QtQuick.Shapes

import QGroundControl
import QGroundControl.Controls

/// Turns a motor while it is held. The ring around the disc is the time that is left.
/// Every way to lose the press (release, another window, a disabled or hidden page) is a stop.
AbstractButton {
    id: root

    property string caption
    /// How long the vehicle turns it at most, in milliseconds
    property int    duration:   3000
    signal held()
    signal letGo()

    readonly property real _k:      ScreenTools.defaultFontPixelHeight / 16
    property real          _left:   0
    /// Not `pressed`: a button that is hidden while Space is down stays pressed until the key comes up
    property bool          _held:   false

    implicitWidth:  Math.round(112 * _k)
    implicitHeight: Math.round(104 * _k)
    focusPolicy:    Qt.TabFocus
    hoverEnabled:   !ScreenTools.isMobile
    opacity:        enabled ? 1 : 0.45
    Accessible.name: text + (caption !== "" ? ", " + caption : "")

    onPressedChanged: pressed ? _hold() : _release()
    onVisibleChanged: if (!visible) { _release() }

    function _hold() {
        _held = true
        time.restart()
        held()
    }
    function _release() {
        if (_held) {
            _held = false
            time.stop()
            _left = 0
            letGo()
        }
    }
    NumberAnimation { id: time; target: root; property: "_left"; from: 1; to: 0; duration: root.duration }

    background: Item { }
    contentItem: Item {
        Rectangle {
            id:             disc
            anchors.horizontalCenter: parent.horizontalCenter
            y:              Math.round(6 * root._k)
            width:          Math.round(60 * root._k)
            height:         width
            radius:         width / 2
            color:          root._held ? Theme.textPrimary : root.hovered ? Theme.fieldHover : Theme.fieldFill
            border.width:   1
            border.color:   root._held ? Theme.textPrimary : Theme.switchOffEdge
            FocusRing { shown: root.visualFocus }

            Text {
                anchors.centerIn:   parent
                text:               root.text
                color:              root._held ? Theme.bgBase : Theme.textPrimary
                font.family:        Theme.fontFamilyUi
                font.pixelSize:     Math.round(21 * root._k)
                font.weight:        Font.DemiBold
            }
        }
        Shape {
            anchors.fill:           disc
            anchors.margins:        -Math.round(5 * root._k)
            visible:                root._left > 0
            preferredRendererType:  Shape.CurveRenderer
            ShapePath {
                strokeColor:    Theme.textPrimary
                strokeWidth:    Math.max(2, 2.4 * root._k)
                fillColor:      "transparent"
                capStyle:       ShapePath.RoundCap
                PathAngleArc {
                    centerX:    disc.width / 2 + Math.round(5 * root._k)
                    centerY:    centerX
                    radiusX:    disc.width / 2 + Math.round(3 * root._k)
                    radiusY:    radiusX
                    startAngle: -90
                    sweepAngle: 360 * root._left
                }
            }
        }
        Text {
            anchors.top:            disc.bottom
            anchors.topMargin:      Math.round(8 * root._k)
            width:                  parent.width
            horizontalAlignment:    Text.AlignHCenter
            text:                   root.caption
            elide:                  Text.ElideRight
            color:                  Theme.textOnGlass
            font.family:            Theme.fontFamilyUi
            font.pixelSize:         Math.round(13 * root._k)
        }
    }
}
