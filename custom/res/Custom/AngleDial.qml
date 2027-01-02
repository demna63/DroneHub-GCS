import QtQuick
import QtQuick.Shapes

import QGroundControl
import QGroundControl.Controls

/// Where one axis of a gimbal may point: the limits to drag on a circle and the direction now. From the side for
/// pitch (forward is right), from above for yaw (forward is up). A move stages the parameter; nothing is sent.
/// As on ThresholdScale: a handle is white where the vehicle has it, teal once moved, with a ring at the old place.
Rectangle {
    id: root

    property string title
    property string minLabel
    property string maxLabel
    /// Yaw: seen from above. Otherwise pitch, seen from the side
    property bool   fromAbove:      false
    property var    minFact:        null
    property var    maxFact:        null
    property var    neutralFact:    null
    /// Direction now in degrees, NaN without one
    property real   live:           NaN

    readonly property var  stage:       QGroundControl.corePlugin.stagedParameters
    readonly property real _k:          ScreenTools.defaultFontPixelHeight / 16
    readonly property real _radius:     Math.round(82 * _k)
    readonly property real _centerX:    Math.round(width / 2 - (fromAbove ? 0 : 28 * _k))
    readonly property real _centerY:    Math.round(46 * _k) + _radius
    readonly property real _reach:      fromAbove ? 180 : 90
    readonly property var  _facts:      [minFact, maxFact]
    readonly property real _low:        _number(minFact)
    readonly property real _high:       _number(maxFact)
    readonly property bool _lost:       isNaN(live)

    implicitHeight: _centerY + _radius + Math.round(20 * _k)
    radius:         Math.round(Theme.radiusCard * _k)
    color:          Theme.cardFill
    visible:        minFact !== null && maxFact !== null

    /// Staged value, or the vehicle's
    function _number(fact) {
        void(stage.revision)
        return fact ? Number((void(fact.value), stage.value(fact))) : NaN
    }
    /// Degrees on the screen, clockwise from the right, for an angle of the axis
    function _screen(angle) { return fromAbove ? angle - 90 : -angle }
    function _pointX(angle, distance) { return _centerX + Math.cos(_screen(angle) * Math.PI / 180) * distance }
    function _pointY(angle, distance) { return _centerY + Math.sin(_screen(angle) * Math.PI / 180) * distance }
    function _angleAt(x, y) {
        const screen = Math.atan2(y - _centerY, x - _centerX) * 180 / Math.PI
        return fromAbove ? screen + 90 : -screen
    }
    function _wrap(angle) { return ((angle + 180) % 360 + 360) % 360 - 180 }

    /// Handles at one place (both at 0, or a full circle) stand side by side, so that each can be taken
    function _handleAngle(index) {
        const room = 16
        const range = _high - _low
        let aside = 0
        if (range >= 0 && range < room) {
            aside = -(room - range) / 2
        } else if (range <= 360 && 360 - range < room) {
            aside = (room - (360 - range)) / 2
        }
        return index === 0 ? _low + aside : _high - aside
    }

    function _move(index, angle) {
        const fact = _facts[index]
        let low = Math.max(-_reach, fact.min)
        let high = Math.min(_reach, fact.max)
        // The limits must not cross
        if (index === 0) {
            high = Math.min(high, _high - 1)
        } else {
            low = Math.max(low, _low + 1)
        }
        if (low <= high) {
            stage.set(fact, Math.max(low, Math.min(high, Math.round(angle))).toFixed(6))
        }
    }

    Text {
        x:              Math.round(16 * root._k)
        y:              Math.round(12 * root._k)
        text:           root.title
        color:          Theme.textPrimary
        font.family:    Theme.fontFamilyUi
        font.pixelSize: Math.round(15 * root._k)
        font.weight:    Font.DemiBold
    }
    Text {
        objectName:     "live"
        x:              root.width - width - Math.round(16 * root._k)
        y:              Math.round(11 * root._k)
        visible:        !root._lost
        text:           root._lost ? "" : Math.round(root.live) + "\u00B0"
        color:          Theme.textPrimary
        font.family:    Theme.fontFamilyUi
        font.pixelSize: Math.round(17 * root._k)
        font.weight:    Font.DemiBold
        font.features:  { "tnum": 1 }
    }

    // ---- circle, and the part of it that the limits leave
    Rectangle {
        x:              root._centerX - root._radius
        y:              root._centerY - root._radius
        width:          root._radius * 2
        height:         width
        radius:         root._radius
        color:          "transparent"
        border.width:   Math.max(1, Math.round(1.5 * root._k))
        border.color:   Theme.rowDivider
    }
    Shape {
        anchors.fill:           parent
        preferredRendererType:  Shape.CurveRenderer
        ShapePath {
            fillColor:      Theme.meterTrack
            strokeWidth:    -1
            startX:         root._centerX
            startY:         root._centerY
            PathAngleArc {
                moveToStart:    false
                centerX:        root._centerX
                centerY:        root._centerY
                radiusX:        root._radius
                radiusY:        root._radius
                startAngle:     isNaN(root._low) || isNaN(root._high) ? 0 : root._screen(root.fromAbove ? root._low : root._high)
                sweepAngle:     root._high > root._low ? Math.min(360, root._high - root._low) : 0
            }
            PathLine { x: root._centerX; y: root._centerY }
        }
    }

    // ---- neutral position: a tick on the circle
    Rectangle {
        readonly property real angle: root._number(root.neutralFact)
        objectName:     "neutral"
        visible:        !isNaN(angle)
        width:          Math.round(12 * root._k)
        height:         Math.max(2, Math.round(2.4 * root._k))
        radius:         height / 2
        x:              visible ? root._pointX(angle, root._radius - Math.round(10 * root._k)) - width / 2 : 0
        y:              visible ? root._pointY(angle, root._radius - Math.round(10 * root._k)) - height / 2 : 0
        rotation:       visible ? root._screen(angle) : 0
        color:          root.neutralFact && (void(root.stage.revision), root.stage.contains(root.neutralFact)) ? Theme.telemetryAccent : Theme.textOnGlassQuiet
    }

    // ---- camera: points where the gimbal does, or quietly forward while that is not known
    Item {
        x:          root._centerX
        y:          root._centerY
        rotation:   root._screen(root._lost ? 0 : root.live)
        opacity:    root._lost ? 0.45 : 1

        Rectangle {
            objectName: "ray"
            visible:    !root._lost
            x:          Math.round(30 * root._k)
            y:          -height / 2
            width:      root._radius - x - Math.round(4 * root._k)
            height:     Math.max(2, Math.round(2.4 * root._k))
            radius:     height / 2
            color:      Theme.textPrimary
        }
        Rectangle {
            x:              Math.round(8 * root._k)
            y:              -height / 2
            width:          Math.round(16 * root._k)
            height:         Math.round(18 * root._k)
            radius:         Math.round(3 * root._k)
            color:          Theme.knobFill
            border.width:   Math.max(1, Math.round(1.6 * root._k))
            border.color:   Theme.textPrimary
        }
        Rectangle {
            x:              -Math.round(20 * root._k)
            y:              -height / 2
            width:          Math.round(34 * root._k)
            height:         Math.round(30 * root._k)
            radius:         Math.round(8 * root._k)
            color:          Theme.knobFill
            border.width:   Math.max(1, Math.round(1.6 * root._k))
            border.color:   Theme.textPrimary
        }
    }

    // ---- where the vehicle still has a moved limit
    Repeater {
        model: 2
        Rectangle {
            required property int index
            readonly property var  fact:    root._facts[index]
            /// What it has confirmed: the Fact can hold the new value before the vehicle answers
            readonly property real angle:   fact ? (void(root.stage.revision), void(fact.value), Number(root.stage.vehicleValue(fact))) : NaN
            objectName:     "was" + index
            visible:        !!fact && (void(root.stage.revision), root.stage.contains(fact))
            width:          Math.round(12 * root._k)
            height:         width
            radius:         width / 2
            x:              visible ? root._pointX(angle, root._radius) - width / 2 : 0
            y:              visible ? root._pointY(angle, root._radius) - height / 2 : 0
            color:          Theme.knobFill
            border.width:   Math.max(1, Math.round(1.6 * root._k))
            border.color:   Theme.textPrimary
        }
    }

    // ---- handles
    Repeater {
        model: 2
        Item {
            id: handle
            required property int index
            readonly property var   fact:   root._facts[index]
            readonly property real  value:  index === 0 ? root._low : root._high
            readonly property real  angle:  root._handleAngle(index)
            readonly property bool  staged: { void(root.stage.revision); return fact ? root.stage.contains(fact) : false }
            /// The ring is for the keyboard: a press takes the focus too, but the pointer shows the place itself
            property bool byPointer:        false

            objectName:         "limit" + index
            visible:            !isNaN(angle)
            x:                  visible ? root._pointX(angle, root._radius) : 0
            y:                  visible ? root._pointY(angle, root._radius) : 0
            z:                  area.pressed ? 2 : 1
            activeFocusOnTab:   visible && root.enabled
            onActiveFocusChanged: if (!activeFocus) { byPointer = false }
            Keys.onLeftPressed:  _step(-1)
            Keys.onDownPressed:  _step(-1)
            Keys.onRightPressed: _step(1)
            Keys.onUpPressed:    _step(1)
            function _step(steps) {
                byPointer = false
                if (!root.stage.writing) {
                    root._move(index, value + steps)
                }
            }
            Accessible.role:    Accessible.Slider
            Accessible.name:    root.title + ": " + (index === 0 ? root.minLabel : root.maxLabel)

            Rectangle {
                anchors.centerIn:   parent
                width:              Math.round((area.pressed ? 24 : area.containsMouse && area.enabled ? 22 : 20) * root._k)
                Behavior on width { NumberAnimation { duration: Theme.motionHover; easing.type: Easing.OutCubic } }
                height:             width
                radius:             width / 2
                color:              Theme.knobFill
                border.width:       Math.max(2, Math.round(2.4 * root._k))
                border.color:       handle.staged ? Theme.telemetryAccent : Theme.textPrimary
                FocusRing { shown: handle.activeFocus && !handle.byPointer }
            }
            MouseArea {
                id:                 area
                anchors.centerIn:   parent
                width:              Math.round(40 * root._k)
                height:             width
                enabled:            !root.stage.writing
                preventStealing:    true
                hoverEnabled:       !ScreenTools.isMobile
                cursorShape:        Qt.PointingHandCursor
                property real last:     0   ///< angle of the pointer
                property real target:   0   ///< follows the pointer, also past the end of the scale
                function _pointer(mouse) {
                    const at = mapToItem(root, mouse.x, mouse.y)
                    return root._angleAt(at.x, at.y)
                }
                onPressed:          (mouse) => {
                    last = _pointer(mouse)
                    target = handle.value
                    handle.byPointer = true
                    handle.forceActiveFocus()
                }
                onPositionChanged:  (mouse) => {
                    if (pressed) {
                        const now = _pointer(mouse)
                        target += root._wrap(now - last)
                        last = now
                        root._move(handle.index, target)
                    }
                }
            }
        }
    }
}
