import QtQuick
import QtQuick.Shapes

import QGroundControl
import QGroundControl.Controls

import "PidMetrics.js" as PidMetrics

/// Live drawing of what the flight controller asks for (teal, dashed) and what the vehicle does (white), with
/// the last seconds judged: overshoot, delay, and what they look like. Stopped, it can be dragged back.
Item {
    id: root

    /// Read at every sample; NaN when the vehicle does not send it
    property var    target:     () => NaN
    property var    response:   () => NaN
    property string unit
    /// Angle instead of rate, and the axis that turns through north
    property bool   angle:      false
    property bool   yaw:        false
    /// The longest delay that is looked for, s
    property real   mostLag:    0.4
    property bool   running:    true
    /// Seconds on the screen; the wheel changes them
    property real   seconds:    5
    property real   mostSeconds: 30
    /// Smallest half of the vertical range: less would only enlarge the noise
    property real   minHalfRange: angle ? 5 : 10
    /// The middle of the range goes with the values, which can be far from zero: a heading, a place
    property bool   follows:    angle && yaw

    /// As in PidMetrics.evaluate()
    readonly property string verdict:   _result.verdict
    readonly property real   overshoot: _result.overshoot
    readonly property real   delay:     _result.delay

    readonly property real _k:          ScreenTools.defaultFontPixelHeight / 16
    readonly property real _interval:   0.02
    readonly property int  _history:    Math.round(180 / _interval)
    readonly property int  _judged:     Math.round(12 / _interval)
    readonly property real _left:       Math.round(58 * _k)
    readonly property real _plotHeight: Math.round(168 * _k)
    property var  _asked:   []
    property var  _got:     []
    property int  _judgeFrom: 0         ///< samples before it belong to other gains
    property int  _back:    0           ///< samples that the view is dragged back by
    property int  _tick:    0
    property real _lastTime: 0
    property var  _result:  ({ verdict: "none", moves: 0, overshoot: NaN, delay: NaN })
    property real _middle:  0
    property real _half:    minHalfRange
    property real _step:    5
    /// Asked and got: lists of lines, as a line breaks where nothing came; and the areas between the two
    property var  _lines:   [[], []]
    property var  _between: []
    property var  _heads:   [null, null]

    implicitHeight: _plotHeight + legend.height + Math.round(26 * _k)

    onAngleChanged:     clear()
    onRunningChanged:   { _lastTime = 0; if (running) { _back = 0 } }
    onSecondsChanged:   _draw()
    onWidthChanged:     _draw()

    function clear() {
        _asked = []
        _got = []
        _back = 0
        _lastTime = 0
        judgeAnew()
        _draw()
    }
    /// The gains changed: what was measured before says nothing about the new ones
    function judgeAnew() {
        _judgeFrom = _got.length
        _result = { verdict: "none", moves: 0, overshoot: NaN, delay: NaN }
    }
    function _sample(asked, got) {
        if (angle && yaw) {
            got = PidMetrics.unwrap(got, _got.length ? _got[_got.length - 1] : NaN)
            asked = PidMetrics.unwrap(asked, got)
        }
        _asked.push(asked)
        _got.push(got)
        if (_got.length > _history + 500) {
            _asked.splice(0, 500)
            _got.splice(0, 500)
            _judgeFrom = Math.max(0, _judgeFrom - 500)
        }
    }
    function _judge() {
        const from = Math.max(_judgeFrom, _got.length - _judged)
        const asked = _asked.slice(from), got = _got.slice(from)
        if (asked.some(isNaN) || got.some(isNaN)) {
            judgeAnew()
            return
        }
        _result = PidMetrics.evaluate(asked, got, _interval, PidMetrics.limits(angle, yaw, mostLag))
    }
    function _draw() {
        const shown = Math.round(seconds / _interval), end = _got.length - _back, from = Math.max(0, end - shown)
        const asked = _asked.slice(from, end), got = _got.slice(from, end)
        let low = Infinity, high = -Infinity
        for (const value of asked.concat(got)) {
            if (!isNaN(value)) {
                low = Math.min(low, value)
                high = Math.max(high, value)
            }
        }
        const around = follows && high >= low ? Math.round((low + high) / 4 / minHalfRange) * 2 * minHalfRange : 0
        const need = high >= low ? Math.max(high - around, around - low) * 1.05 : 0
        const half = Math.max(minHalfRange, need)
        _step = PidMetrics.niceStep(half)
        _half = Math.ceil(half / _step - 1e-6) * _step
        _middle = around
        // A point for every three pixels, at the same samples from one drawing to the next: else the line would shimmer
        const wide = lines.width - Math.round(6 * _k), apart = Math.max(0.1, shown * 3 * _k / Math.max(1, wide)), places = []
        for (let place = Math.ceil(from / apart) * apart; place < end - 1; place += apart) {
            places.push(place)
        }
        if (end > from) {
            places.push(end - 1)
        }
        // The line starts left of the view: its first visible part must not change as it moves out
        const before = Math.max(0, from - 25)
        const curves = [_asked, _got].map(list => PidMetrics.smooth(PidMetrics.knots(list, before, end), places))
        const at = (i, curve) => Qt.point(wide * (places[i] - from) / shown, _y(curve[i]))
        /// Runs of places where \a has is true: [[first, last]]
        const runs = has => {
            const found = []
            places.forEach((place, i) => {
                if (has(i)) {
                    if (i > 0 && found.length && found[found.length - 1][1] === i - 1) {
                        found[found.length - 1][1] = i
                    } else {
                        found.push([i, i])
                    }
                }
            })
            return found.filter(run => run[1] > run[0])
        }
        const line = (curve, run) => {
            const points = []
            for (let i = run[0]; i <= run[1]; i++) {
                points.push(at(i, curve))
            }
            return points
        }
        _lines = curves.map(curve => runs(i => !isNaN(curve[i])).map(run => line(curve, run)))
        _between = runs(i => !isNaN(curves[0][i]) && !isNaN(curves[1][i])).map(run => line(curves[0], run).concat(line(curves[1], run).reverse()))
        const newest = places.length - 1
        _heads = curves.map(curve => newest >= 0 && !isNaN(curve[newest]) ? at(newest, curve) : null)
    }
    function _y(value) { return _plotHeight / 2 - (value - _middle) / _half * (_plotHeight / 2 - 10 * _k) }

    Timer {
        interval:   20
        repeat:     true
        running:    root.running && root.visible
        onTriggered: {
            // Timers come late: as many samples as time has passed, so that a second stays a second
            const now = Date.now() / 1000
            if (root._lastTime === 0 || now - root._lastTime > 1) {
                root._lastTime = now - root._interval
            }
            const count = Math.floor((now - root._lastTime) / root._interval + 1e-6)
            for (let i = 0; i < count; i++) {
                root._sample(Number(root.target()), Number(root.response()))
            }
            root._lastTime += count * root._interval
            root._tick++
            // A short view moves fast: every sample, so that it glides
            if (root.seconds <= 10 || root._tick % 2 === 0) {
                root._draw()
            }
            if (root._tick % 25 === 0) {
                root._judge()
            }
        }
    }

    Accessible.role:    Accessible.Graphic
    Accessible.name:    qsTranslate("PIDTuning", "Setpoint") + ", " + qsTranslate("PIDTuning", "Response")

    Rectangle {
        width:  parent.width
        height: parent.height
        radius: Math.round(Theme.radiusCard * root._k)
        color:  Theme.cardFill
    }

    Item {
        id:     plot
        y:      Math.round(8 * root._k)
        width:  parent.width - Math.round(12 * root._k)
        height: root._plotHeight
        clip:   true

        // Zero and the ends
        Repeater {
            model: [root._half, 0, -root._half]
            Item {
                required property real modelData
                y: root._y(root._middle + modelData)
                Rectangle {
                    x:      root._left
                    width:  plot.width - x
                    height: 1
                    color:  parent.modelData === 0 ? Theme.fieldHover : Theme.rowDivider
                }
                Text {
                    x:                      0
                    width:                  root._left - Math.round(8 * root._k)
                    y:                      -height / 2
                    horizontalAlignment:    Text.AlignRight
                    text:                   Number((root._middle + parent.modelData).toFixed(1))
                    color:                  Theme.textOnGlassQuiet
                    font.family:            Theme.fontFamilyNumeric
                    font.pixelSize:         Math.round(12.5 * root._k)
                }
            }
        }
        Item {
            id:             lines
            x:              root._left
            width:          plot.width - x
            height:         plot.height
            clip:           true
            onWidthChanged: root._draw()

            // How far the vehicle is from what was asked
            Shape {
                objectName: "missArea"
                ShapePath {
                    strokeColor:    "transparent"
                    fillColor:      Theme.meterTrack
                    fillRule:       ShapePath.OddEvenFill
                    PathMultiline { paths: root._between }
                }
            }
            Repeater {
                model: 2
                Shape {
                    id: line
                    required property int index
                    objectName:             index === 0 ? "askedLine" : "gotLine"
                    preferredRendererType:  Shape.CurveRenderer
                    ShapePath {
                        strokeColor:    line.index === 0 ? Theme.telemetryAccent : Theme.textPrimary
                        strokeWidth:    (line.index === 0 ? 1.6 : 2.8) * root._k
                        fillColor:      "transparent"
                        joinStyle:      ShapePath.RoundJoin
                        capStyle:       ShapePath.RoundCap
                        PathMultiline { paths: root._lines[line.index] }
                    }
                }
            }
            // Where the two are now
            Repeater {
                model: 2
                Rectangle {
                    required property int index
                    readonly property var _at: root._heads[index]
                    visible:    root.running && !!_at
                    width:      (index === 0 ? 6 : 9) * root._k
                    height:     width
                    radius:     width / 2
                    x:          (_at ? _at.x : 0) - width / 2
                    y:          (_at ? _at.y : 0) - height / 2
                    color:      index === 0 ? Theme.telemetryAccent : Theme.textPrimary
                }
            }
        }
        MouseArea {
            anchors.fill:       parent
            // A moving line cannot be dragged, and the page must still scroll by touch
            preventStealing:    !root.running
            cursorShape:        root.running ? Qt.ArrowCursor : Qt.SizeHorCursor
            property real grab:     0
            property int  grabBack: 0
            onPressed:          (mouse) => { grab = mouse.x; grabBack = root._back }
            onPositionChanged:  (mouse) => {
                if (!root.running) {
                    const shown = root.seconds / root._interval
                    const most = Math.max(0, root._got.length - Math.round(shown))
                    root._back = Math.max(0, Math.min(most, grabBack + Math.round((mouse.x - grab) / (plot.width - root._left) * shown)))
                    root._draw()
                }
            }
            onWheel:            (wheel) => {
                root._back = 0
                root.seconds = Math.max(2, Math.min(root.mostSeconds, root.seconds * (wheel.angleDelta.y > 0 ? 1 / 1.2 : 1.2)))
            }
        }
    }

    Flow {
        id:         legend
        x:          Math.round(14 * root._k)
        y:          plot.y + plot.height + Math.round(6 * root._k)
        width:      parent.width - x * 2
        spacing:    Math.round(16 * root._k)
        Repeater {
            model: [{ text: qsTranslate("PIDTuning", "Setpoint"), tone: Theme.telemetryAccent, thick: 1.6 },
                    { text: qsTranslate("PIDTuning", "Response"), tone: Theme.textPrimary, thick: 2.8 }]
            Row {
                id: entry
                required property var modelData
                spacing: Math.round(7 * root._k)
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width:                  Math.round(20 * root._k)
                    height:                 entry.modelData.thick * root._k
                    radius:                 height / 2
                    color:                  entry.modelData.tone
                }
                Text {
                    text:           entry.modelData.text
                    color:          Theme.textOnGlass
                    font.family:    Theme.fontFamilyUi
                    font.pixelSize: Math.round(13 * root._k)
                }
            }
        }
        Text {
            text:           root.unit + ", " + root.seconds.toFixed(0) + " " + qsTranslate("PIDTuning", "sec")
            color:          Theme.textOnGlassQuiet
            font.family:    Theme.fontFamilyUi
            font.pixelSize: Math.round(13 * root._k)
        }
    }
}
