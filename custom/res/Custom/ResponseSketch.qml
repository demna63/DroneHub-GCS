import QtQuick
import QtQuick.Shapes

import QGroundControl
import QGroundControl.Controls

/// How the tilt follows the stick, with the values of the vehicle (white) and with the ones that wait (teal).
/// An example to compare two settings with: the vehicle is not measured, and the curve of its own gain always
/// has the same damping. A higher gain is faster and overshoots more, a lower one is slower.
Item {
    id: root

    /// Gain of the vehicle and the one that waits
    property real gain:             1
    property real stagedGain:       gain
    /// Input time constant (ATC_INPUT_TC), s
    property real smoothing:        0.15
    property real stagedSmoothing:  smoothing
    readonly property bool changed: Math.abs(stagedGain - gain) > 1e-6 || Math.abs(stagedSmoothing - smoothing) > 1e-6

    readonly property real _k:          ScreenTools.defaultFontPixelHeight / 16
    readonly property int  _steps:      200
    readonly property real _seconds:    1.2
    readonly property real _bottom:     Math.round(116 * _k)
    readonly property real _top:        Math.round(34 * _k)
    readonly property bool _wide:       width >= 520 * _k
    readonly property real _curveWidth: _wide ? width - Math.round(190 * _k) : width
    readonly property real _start:      Math.round(18 * _k)
    readonly property var  _now:        response(1, smoothing)
    readonly property var  _next:       response(gain > 0 ? stagedGain / gain : 1, stagedSmoothing)

    implicitHeight: legend.y + legend.height

    /// Tilt after a step of the stick to 1, in _steps + 1 samples. \a ratio is the gain against the vehicle's.
    function response(ratio, smooth) {
        const r = Math.max(0.05, Math.min(20, ratio))
        const w = 17 * Math.sqrt(r), z = Math.max(0.16, Math.min(1.6, 0.78 * Math.pow(r, -0.75)))
        const parts = 4, dt = _seconds / _steps / parts
        const list = [0]
        let y = 0, v = 0
        for (let i = 1; i <= _steps * parts; i++) {
            const a = smooth < 0.005 ? 1e3 : i * dt * 2.4 / smooth
            const target = 1 - Math.exp(-a) * (1 + a)
            v += (w * w * (target - y) - 2 * z * w * v) * dt
            y += v * dt
            if (i % parts === 0) {
                list.push(y)
            }
        }
        return list
    }
    function _points(samples) {
        const span = _curveWidth - _start
        return [Qt.point(0, _bottom)].concat(samples.map((y, i) => Qt.point(_start + span * i / _steps, _bottom - y * (_bottom - _top))))
    }

    onChangedChanged:           play()
    onStagedGainChanged:        play()
    onStagedSmoothingChanged:   play()
    /// The vehicle tilts once to the curve when the page opens and after a change, and then rests
    function play() {
        if (visible) {
            tilt.restart()
        }
    }

    Accessible.role:    Accessible.Graphic
    Accessible.name:    note.text

    // ---- the stick
    Shape {
        ShapePath {
            strokeColor:    Theme.scaleTick
            strokeWidth:    Math.max(1, 1.5 * root._k)
            strokeStyle:    ShapePath.DashLine
            dashPattern:    [4, 4]
            fillColor:      "transparent"
            PathPolyline {
                path: [Qt.point(0, root._bottom), Qt.point(root._start, root._bottom), Qt.point(root._start, root._top), Qt.point(root._curveWidth, root._top)]
            }
        }
    }
    Repeater {
        model: 2
        Shape {
            id: curve
            required property int index
            readonly property bool next: index === 1
            objectName: next ? "changedCurve" : "vehicleCurve"
            visible:    !next || root.changed
            opacity:    !next && root.changed ? 0.6 : 1
            ShapePath {
                strokeColor:    curve.next ? Theme.telemetryAccent : Theme.textPrimary
                strokeWidth:    Math.max(1.5, 2.4 * root._k)
                fillColor:      "transparent"
                joinStyle:      ShapePath.RoundJoin
                capStyle:       ShapePath.RoundCap
                PathPolyline { path: root._points(curve.next ? root._next : root._now) }
            }
        }
    }

    // ---- the vehicle from behind
    Item {
        visible:    root._wide
        x:          root._curveWidth + Math.round(24 * root._k)
        width:      root.width - x
        height:     root._bottom

        Shape {
            id: craft
            property real at: 1
            readonly property real tiltNow: root._next[Math.round(at * root._steps)]
            x:          parent.width / 2
            y:          parent.height * 0.58
            scale:      0.9 * root._k
            rotation:   tilt.running ? tiltNow * 20 : 0
            transformOrigin: Item.TopLeft
            ShapePath {
                strokeColor:    Theme.frameLine
                strokeWidth:    2
                fillColor:      Theme.frameDisc
                capStyle:       ShapePath.RoundCap
                joinStyle:      ShapePath.RoundJoin
                PathSvg { path: "M-62 0H62M-62 0V-14M62 0V-14M-86 -16H-38M38 -16H86M-12 12L-20 26M12 12L20 26M-9 -10H9A8 8 0 0 1 17 -2V4A8 8 0 0 1 9 12H-9A8 8 0 0 1 -17 4V-2A8 8 0 0 1 -9 -10Z" }
            }
            SequentialAnimation {
                id: tilt
                PropertyAction  { target: craft; property: "at"; value: 0 }
                NumberAnimation { target: craft; property: "at"; from: 0; to: 1; duration: root._seconds * 1000 }
                PauseAnimation  { duration: 500 }
            }
            Behavior on rotation {
                enabled: !tilt.running
                NumberAnimation { duration: Theme.motionPanel; easing.type: Easing.OutCubic }
            }
        }
    }

    // ---- what the lines are
    Flow {
        id:         legend
        y:          root._bottom + Math.round(12 * root._k)
        width:      parent.width
        spacing:    Math.round(16 * root._k)

        Repeater {
            model: [{ text: qsTr("Stick"), tone: Theme.scaleTick, shown: true },
                    { text: qsTr("Now"), tone: Theme.textPrimary, shown: true },
                    { text: qsTr("After the change"), tone: Theme.telemetryAccent, shown: root.changed }]
            Row {
                required property var modelData
                visible:    modelData.shown
                spacing:    Math.round(7 * root._k)
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width:  Math.round(16 * root._k)
                    height: Math.max(2, Math.round(2.4 * root._k))
                    radius: height / 2
                    color:  parent.modelData.tone
                }
                Text {
                    text:           parent.modelData.text
                    color:          Theme.textOnGlass
                    font.family:    Theme.fontFamilyUi
                    font.pixelSize: Math.round(13 * root._k)
                }
            }
        }
        Text {
            id:             note
            width:          Math.min(implicitWidth, legend.width)
            text:           qsTr("An example to compare with, not measured on the vehicle")
            color:          Theme.textOnGlassQuiet
            wrapMode:       Text.WordWrap
            font.family:    Theme.fontFamilyUi
            font.pixelSize: Math.round(13 * root._k)
        }
    }
}
