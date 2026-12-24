/****************************************************************************
 * DroneHub GCS — engineer panel (Fly View, right edge).
 *
 * Read-only: motor outputs, power, EKF test ratios, vibration and link quality.
 * Nothing here sends anything to the vehicle.
 *
 * Sources: SERVO_OUTPUT_RAW (Vehicle::servoOutputsChanged) mapped to motors through the
 * output-function parameters; the first battery; estimatorStatus (PX4 ESTIMATOR_STATUS,
 * ArduPilot EKF_STATUS_REPORT via VehicleEstimatorStatus-ekf-status-report.patch);
 * vibration; rcRSSI, radioStatus and the MAVLink loss rate.
 ****************************************************************************/

import QtQuick
import QtQuick.Layouts
import QtQuick.Shapes

import QGroundControl
import QGroundControl.Controls
import QGroundControl.FactControls

import "MotorLayout.js" as MotorLayout

Item {
    id: panel

    /// Map item to blur under the glass
    property Item   mapControl:     null
    /// Frosted glass only while the map is the full-window item (not the PiP)
    property bool   glassAvailable: false
    property bool   open:           false
    property real   maxHeight:      400

    /// 0 closed … 1 open; the layer positions the panel from it
    property real   progress:       open ? 1 : 0
    Behavior on progress { NumberAnimation { duration: Theme.motionPanel; easing.type: Easing.OutCubic } }

    readonly property var  vehicle:     QGroundControl.multiVehicleManager.activeVehicle
    /// Same rule as the HUD; not from maxHeight, which itself depends on the panel width
    readonly property bool _compact:    ScreenTools.isMobile || ScreenTools.isFakeMobile || (parent ? parent.height < 560 : false)
    readonly property real _k:          _compact ? 0.9 : 1.0
    readonly property real _pad:        Math.round(20 * _k)
    readonly property real _innerWidth: width - _pad * 2

    // Text sizes (px). Labels never go below 12 px.
    readonly property real _fTitle:     Math.max(12, Math.round(13.5 * _k))
    readonly property real _fLabel:     Math.max(12, Math.round(13.5 * _k))
    readonly property real _fValue:     Math.round(15 * _k)
    readonly property real _fBig:       Math.round(21 * _k)
    readonly property real _fUnit:      Math.max(12, Math.round(13 * _k))

    width:      _compact ? Math.min(292, Math.max(240, (parent ? parent.width : 600) * 0.42)) : 316
    height:     Math.min(maxHeight, body.implicitHeight + _pad + Math.round(8 * _k))
    visible:    progress > 0
    opacity:    progress
    enabled:    open

    Accessible.role:    Accessible.Pane
    Accessible.name:    qsTr("Engineer panel")

    GlassPanel {
        anchors.fill:   parent
        z:              -1
        source:         panel.mapControl
        live:           panel.glassAvailable
        darkSource:     !panel.mapControl || panel.mapControl.isSatelliteMap !== false
        cornerRadius:   Math.round(28 * panel._k)
        trackedItems:   [panel, panel.parent]
    }

    // The panel takes the map's clicks and wheel under it, not the map.
    MouseArea {
        anchors.fill:       parent
        acceptedButtons:    Qt.AllButtons
        onWheel:            (wheel) => wheel.accepted = true
    }

    Flickable {
        id:                 flick
        anchors.fill:       parent
        anchors.topMargin:  panel._pad - 2
        anchors.leftMargin: panel._pad
        anchors.rightMargin: panel._pad
        contentWidth:       width
        contentHeight:      body.implicitHeight
        interactive:        contentHeight > height
        boundsBehavior:     Flickable.StopAtBounds
        clip:               true

        ColumnLayout {
            id:         body
            width:      flick.width
            spacing:    0

            // ---- motors ----
            Section {
                title:  qsTr("Motors, %")
                first:  true

                Item {
                    Layout.fillWidth:       true
                    Layout.preferredHeight: panel._asQuad ? Math.round((panel._plusFrame ? 200 : 164) * panel._k)
                                            : motorGrid.implicitHeight
                    visible:                panel._motorMap.length > 0

                    // Quad: rings where the motors are, around a top view of the frame
                    Item {
                        id:             quadView
                        anchors.fill:   parent
                        visible:        panel._asQuad

                        readonly property real cx: width / 2
                        readonly property real cy: height / 2

                        Shape {
                            anchors.fill:           parent
                            preferredRendererType:  Shape.CurveRenderer
                            ShapePath {
                                strokeColor:    "#57FFFFFF"
                                strokeWidth:    5 * panel._k
                                fillColor:      "transparent"
                                capStyle:       ShapePath.RoundCap
                                PathSvg { path: panel._armsPath(quadView.cx, quadView.cy) }
                            }
                            ShapePath {
                                strokeColor:    "#66FFFFFF"
                                strokeWidth:    1
                                fillColor:      "#29FFFFFF"
                                PathSvg { path: panel._bodyPath(quadView.cx, quadView.cy) }
                            }
                        }
                        // Nose
                        Rectangle {
                            width:  5.2 * panel._k
                            height: width
                            radius: width / 2
                            color:  Theme.telemetryAccent
                            x:      quadView.cx - width / 2
                            y:      quadView.cy - 13 * panel._k - height / 2
                        }

                        Repeater {
                            model: panel._asQuad ? 4 : 0
                            MotorRing {
                                readonly property point _p: panel._place(panel._motorMap[index].n, quadView.cx, quadView.cy)
                                motorIndex: index
                                radius:     30 * panel._k
                                x:          _p.x - width / 2
                                y:          _p.y - height / 2
                            }
                        }
                    }

                    // Any other frame: rings in motor order
                    GridLayout {
                        id:             motorGrid
                        anchors.left:   parent.left
                        anchors.right:  parent.right
                        visible:        !panel._asQuad
                        // As many rings as fit side by side
                        columns:        Math.max(1, Math.min(panel._motorMap.length, Math.floor(panel._innerWidth / (60 * panel._k))))
                        columnSpacing:  0
                        rowSpacing:     Math.round(6 * panel._k)

                        Repeater {
                            model: !panel._asQuad ? panel._motorMap.length : 0
                            Item {
                                Layout.fillWidth:       true
                                Layout.preferredHeight: ring.height
                                MotorRing {
                                    id:                         ring
                                    motorIndex:                 index
                                    radius:                     26 * panel._k
                                    anchors.horizontalCenter:   parent.horizontalCenter
                                }
                            }
                        }
                    }
                }

                Text {
                    Layout.fillWidth:   true
                    Layout.topMargin:   Math.round(4 * panel._k)
                    visible:            panel._motorMap.length === 0
                    text:               !panel.vehicle ? Theme.emptyValue
                                        : !panel._paramsReady ? qsTr("Waiting for parameters")
                                        : qsTr("No motor outputs in the parameters")
                    color:              Theme.textOnGlass
                    font.family:        Theme.fontFamilyUi
                    font.pixelSize:     panel._fLabel
                    wrapMode:           Text.WordWrap
                }
                Text {
                    Layout.fillWidth:   true
                    visible:            panel._motorMap.length > 0 && !panel._servoFresh
                    text:               qsTr("No output data from the vehicle")
                    color:              Theme.textOnGlass
                    font.family:        Theme.fontFamilyUi
                    font.pixelSize:     panel._fLabel
                    wrapMode:           Text.WordWrap
                }
            }

            // ---- power ----
            Section {
                title: qsTr("Power")

                RowLayout {
                    Layout.fillWidth:   true
                    spacing:            0
                    BigValue {
                        Layout.preferredWidth:  panel._innerWidth * 0.37
                        value:  panel._fmt(panel._volt, 1)
                        unit:   "V"
                        label:  qsTr("Voltage")
                        valueColor: panel._battColor
                    }
                    BigValue {
                        Layout.preferredWidth:  panel._innerWidth * 0.33
                        value:  panel._fmt(panel._amp, panel._amp >= 100 ? 0 : 1)
                        unit:   "A"
                        label:  qsTr("Current")
                    }
                    BigValue {
                        Layout.preferredWidth:  panel._innerWidth * 0.30
                        value:  isNaN(panel._watt) ? Theme.emptyValue
                                : panel._watt < 1000 ? Math.round(panel._watt).toString() : (panel._watt / 1000).toFixed(1)
                        unit:   !isNaN(panel._watt) && panel._watt < 1000 ? "W" : "kW"
                        label:  qsTr("Draw")
                    }
                }

                // Last two minutes: voltage line above, current as an area below
                Shape {
                    Layout.fillWidth:       true
                    Layout.preferredHeight: Math.round(64 * panel._k)
                    Layout.topMargin:       Math.round(9 * panel._k)
                    preferredRendererType:  Shape.CurveRenderer
                    ShapePath {
                        strokeWidth:    -1
                        fillGradient: LinearGradient {
                            x1: 0; y1: 0; x2: 0; y2: 64 * panel._k
                            GradientStop { position: 0.45; color: "#4DFFFFFF" }
                            GradientStop { position: 1.0;  color: "#08FFFFFF" }
                        }
                        PathSvg { path: panel._ampArea }
                    }
                    ShapePath {
                        strokeColor:    "#B8FFFFFF"
                        strokeWidth:    1.2
                        fillColor:      "transparent"
                        PathSvg { path: panel._ampPath }
                    }
                    ShapePath {
                        strokeColor:    Theme.textPrimary
                        strokeWidth:    1.6
                        fillColor:      "transparent"
                        joinStyle:      ShapePath.RoundJoin
                        PathSvg { path: panel._voltPath }
                    }
                    EndDot { point: panel._voltEnd }
                }
            }

            // ---- EKF ----
            Section {
                title: "EKF"
                MeterRow { label: qsTr("Velocity"); value: panel._ekf("velRatio") }
                MeterRow { label: qsTr("Position"); value: panel._ekf("horizPosRatio") }
                MeterRow { label: qsTr("Height");   value: panel._ekf("vertPosRatio") }
                MeterRow { label: qsTr("Compass");  value: panel._ekf("magRatio") }
            }

            // ---- vibration ----
            Section {
                title: qsTr("Vibration, m/s²")
                MeterRow { label: "X"; value: panel._vib("xAxis"); max: 60; warnAt: 30; critAt: 60; decimals: 1 }
                MeterRow { label: "Y"; value: panel._vib("yAxis"); max: 60; warnAt: 30; critAt: 60; decimals: 1 }
                MeterRow { label: "Z"; value: panel._vib("zAxis"); max: 60; warnAt: 30; critAt: 60; decimals: 1 }
                RowLayout {
                    Layout.fillWidth:   true
                    Layout.preferredHeight: Math.round(25 * panel._k)
                    Text {
                        text:           qsTr("Clipping")
                        color:          Theme.textOnGlass
                        font.family:    Theme.fontFamilyUi
                        font.pixelSize: panel._fLabel
                    }
                    Item { Layout.fillWidth: true }
                    Text {
                        text:           panel._clipText
                        color:          panel._clipTotal > 0 ? Theme.warning
                                        : panel._clipText === Theme.emptyValue ? Theme.textDisabled : Theme.textPrimary
                        font.family:    Theme.fontFamilyUi
                        font.pixelSize: panel._fValue
                        font.weight:    Font.Medium
                        font.features:  { "tnum": 1 }
                    }
                }
            }

            // ---- link ----
            Section {
                title: qsTr("Link")

                Shape {
                    visible:                panel._rssiPath !== ""   // no RC signal value: no empty gap
                    Layout.fillWidth:       true
                    Layout.preferredHeight: Math.round(30 * panel._k)
                    Layout.bottomMargin:    Math.round(7 * panel._k)
                    preferredRendererType:  Shape.CurveRenderer
                    ShapePath {
                        strokeColor:    Theme.textPrimary
                        strokeWidth:    1.5
                        fillColor:      "transparent"
                        joinStyle:      ShapePath.RoundJoin
                        PathSvg { path: panel._rssiPath }
                    }
                    EndDot { point: panel._rssiEnd }
                }
                RowLayout {
                    Layout.fillWidth:   true
                    spacing:            Math.round(8 * panel._k)
                    LinkValue {
                        text:   "RC " + (panel._rcValid ? Math.round(panel.vehicle.rcRSSI.rawValue) + " %" : Theme.emptyValue)
                        valid:  panel._rcValid
                    }
                    Item { Layout.fillWidth: true }
                    LinkValue {
                        visible:    panel._radioValid
                        text:       panel._radioValid ? panel.vehicle.radioStatus.lrssi.rawValue + " dBm" : ""
                        valid:      true
                    }
                    Item { Layout.fillWidth: true; visible: panel._radioValid }
                    LinkValue {
                        text:   isNaN(LinkMonitor.lossPercent) ? Theme.emptyValue : qsTr("Loss %1 %").arg(LinkMonitor.lossPercent.toFixed(1))
                        valid:  !isNaN(LinkMonitor.lossPercent)
                        warn:   LinkMonitor.poor
                    }
                }
            }
        }
    }

    // ======================================================================
    // Motors
    // ======================================================================

    /// [{ n: motor number, ch: 0-based output, min, max }] in motor order
    property var    _motorMap:      []
    /// Place of each motor from the parameters: { number: { x, y } }, at most 1 from the centre. Empty when unknown
    property var    _motorPlaces:   ({})
    readonly property bool _plusFrame:  Object.values(_motorPlaces).some(place => Math.abs(place.x) < 0.1)
    /// Four motors with known places are drawn as the frame, anything else as a row of rings with numbers
    readonly property bool _asQuad:     _motorMap.length === 4 && _motorMap.every(motor => _motorPlaces[motor.n] !== undefined)
    readonly property bool _paramsReady: !!vehicle && vehicle.parameterManager.parametersReady
    /// Percent per entry of _motorMap (NaN without data), refreshed at 5 Hz
    property var    _motorPercent:  []
    property var    _motorRpm:      []
    property bool   _servoFresh:    false

    // Written at message rate (up to 50 Hz); only the timer below reads them.
    property var    _servoLatest:   null
    property double _servoTime:     0

    Connections {
        target: panel.vehicle
        ignoreUnknownSignals: true
        function onServoOutputsChanged(servoValues) {
            panel._servoLatest = servoValues
            panel._servoTime = Date.now()
        }
    }

    onVehicleChanged: {
        _servoLatest = null
        _servoTime = 0
        _motorMap = []
        _clearHistory()
        // A new vehicle needs a new FactPanelController
        paramsLoader.active = false
        paramsLoader.active = Qt.binding(() => panel._paramsReady)
    }

    Loader {
        id:                 paramsLoader
        active:             panel._paramsReady
        sourceComponent:    Component { FactPanelController { } }
        onLoaded:           panel._readMotorMap(item)
        onActiveChanged:    if (!active) { panel._motorMap = [] }
    }

    function _param(controller, name, fallback) {
        if (!controller.parameterExists(-1, name)) {
            return fallback
        }
        const v = Number(controller.getParameterFact(-1, name, false).rawValue)
        return isNaN(v) ? fallback : v
    }

    /// ArduPilot: SERVOn_FUNCTION 33…40 = Motor1…8, 82…85 = Motor9…12; range MOT_PWM_MIN/MAX,
    /// or RC3_MIN/MAX when those are 0. PX4: PWM_MAIN_FUNCn 101…112 = Motor1…12 with
    /// PWM_MAIN_MINn/MAXn. Other outputs (AUX, CAN, DShot telemetry) are not mapped.
    function _readMotorMap(controller) {
        const map = []
        if (!vehicle || !controller) {
            _motorMap = map
            return
        }
        if (vehicle.apmFirmware) {
            let lo = _param(controller, "MOT_PWM_MIN", 0)
            let hi = _param(controller, "MOT_PWM_MAX", 0)
            if (!(lo > 0 && hi > lo)) {
                lo = _param(controller, "RC3_MIN", 1000)
                hi = _param(controller, "RC3_MAX", 2000)
            }
            for (let ch = 1; ch <= 16; ch++) {
                const f = _param(controller, "SERVO" + ch + "_FUNCTION", 0)
                const n = (f >= 33 && f <= 40) ? f - 32 : (f >= 82 && f <= 85) ? f - 73 : 0
                if (n > 0) {
                    map.push({ n: n, ch: ch - 1, min: lo, max: hi })
                }
            }
        } else if (vehicle.px4Firmware) {
            for (let ch = 1; ch <= 16; ch++) {
                const f = _param(controller, "PWM_MAIN_FUNC" + ch, 0)
                if (f >= 101 && f <= 112) {
                    map.push({ n: f - 100, ch: ch - 1,
                               min: _param(controller, "PWM_MAIN_MIN" + ch, 1000),
                               max: _param(controller, "PWM_MAIN_MAX" + ch, 2000) })
                }
            }
        }
        map.sort((a, b) => a.n - b.n)
        const layout = MotorLayout.read(vehicle.px4Firmware, name => _param(controller, name, NaN))
        const far = Math.max(...layout.map(motor => Math.max(Math.abs(motor.x), Math.abs(motor.y))), 0)
        const places = {}
        if (far > 0) {
            layout.forEach(motor => { places[motor.n] = { x: motor.x / far, y: motor.y / far } })
        }
        _motorPlaces = places
        _motorMap = map
        _refreshMotors()
    }

    function _refreshMotors() {
        const fresh = _servoLatest !== null && Date.now() - _servoTime < 3000
        const pct = []
        const rpm = []
        const escs = vehicle ? vehicle.escs : null
        for (const m of _motorMap) {
            const raw = fresh && m.ch < _servoLatest.length ? _servoLatest[m.ch] : -1
            pct.push(raw > 0 && m.max > m.min ? Math.max(0, Math.min(100, (raw - m.min) / (m.max - m.min) * 100)) : NaN)
            let r = -1
            if (escs) {
                for (let i = 0; i < escs.count; i++) {
                    const esc = escs.get(i)
                    if (esc && esc.id.rawValue === m.n - 1) {
                        r = esc.rpm.rawValue
                        break
                    }
                }
            }
            rpm.push(r)
        }
        _servoFresh = fresh
        _motorPercent = pct
        _motorRpm = rpm
    }

    Timer {
        interval:   200
        repeat:     true
        running:    panel.visible && panel._motorMap.length > 0
        onTriggered: panel._refreshMotors()
    }

    /// The rings need room between them, so a frame is drawn wide, not to scale
    function _place(n, cx, cy) {
        const place = _motorPlaces[n]
        return place ? Qt.point(cx + place.x * (_plusFrame ? 88 : 72) * _k, cy + place.y * (_plusFrame ? 64 : 42) * _k) : Qt.point(cx, cy)
    }

    function _armsPath(cx, cy) {
        let d = ""
        for (const motor of _asQuad ? _motorMap : []) {
            const p = _place(motor.n, cx, cy)
            const a = Math.atan2(p.y - cy, p.x - cx)
            const r0 = 16 * _k, r1 = Math.hypot(p.x - cx, p.y - cy) - 34 * _k
            d += `M${cx + r0 * Math.cos(a)} ${cy + r0 * Math.sin(a)}L${cx + r1 * Math.cos(a)} ${cy + r1 * Math.sin(a)}`
        }
        return d
    }

    function _bodyPath(cx, cy) {
        const k = _k
        return `M${cx} ${cy - 27 * k}C${cx + 9 * k} ${cy - 22 * k} ${cx + 14 * k} ${cy - 14 * k} ${cx + 14 * k} ${cy - 5 * k}`
             + `V${cy + 14 * k}A${8 * k} ${8 * k} 0 0 1 ${cx + 6 * k} ${cy + 22 * k}H${cx - 6 * k}`
             + `A${8 * k} ${8 * k} 0 0 1 ${cx - 14 * k} ${cy + 14 * k}V${cy - 5 * k}`
             + `C${cx - 14 * k} ${cy - 14 * k} ${cx - 9 * k} ${cy - 22 * k} ${cx} ${cy - 27 * k}Z`
    }

    // ======================================================================
    // Power, EKF, vibration, link
    // ======================================================================

    readonly property var  _battery:    vehicle && vehicle.batteries.count > 0 ? vehicle.batteries.get(0) : null
    readonly property real _volt:       _battery && _battery.voltage.rawValue > 0.5 ? _battery.voltage.rawValue : NaN
    /// MAVLink -1 = not measured
    readonly property real _amp:        _battery && _battery.current.rawValue >= 0 ? _battery.current.rawValue : NaN
    readonly property real _watt: {
        const p = _battery ? _battery.instantPower.rawValue : NaN
        return p > 0 ? p : (!isNaN(_volt) && !isNaN(_amp) ? _volt * _amp : NaN)
    }
    readonly property color _battColor: {
        const pct = _battery ? _battery.percentRemaining.rawValue : NaN
        return isNaN(_volt) ? Theme.textDisabled : pct <= 25 ? Theme.danger : pct <= 50 ? Theme.warning : Theme.textPrimary
    }

    function _fmt(v, decimals) {
        return isNaN(v) ? Theme.emptyValue : v.toFixed(decimals)
    }

    function _ekf(name) {
        const g = vehicle ? vehicle.estimatorStatus : null
        return g && g.telemetryAvailable ? Number(g[name].rawValue) : NaN
    }

    function _vib(name) {
        const g = vehicle ? vehicle.vibration : null
        return g && g.telemetryAvailable ? Number(g[name].rawValue) : NaN
    }

    readonly property var  _vibGroup:   vehicle ? vehicle.vibration : null
    readonly property int  _clipTotal:  _vibGroup && _vibGroup.telemetryAvailable
                                        ? _vibGroup.clipCount1.rawValue + _vibGroup.clipCount2.rawValue + _vibGroup.clipCount3.rawValue : 0
    readonly property string _clipText: _vibGroup && _vibGroup.telemetryAvailable
                                        ? _vibGroup.clipCount1.rawValue + " · " + _vibGroup.clipCount2.rawValue + " · " + _vibGroup.clipCount3.rawValue
                                        : Theme.emptyValue

    readonly property bool _rcValid:    !!vehicle && vehicle.rcRSSI.rawValue > 0 && vehicle.rcRSSI.rawValue <= 100
    readonly property bool _radioValid: !!vehicle && vehicle.radioStatus.telemetryAvailable

    // ---- two-minute history, 2 samples a second ----
    readonly property int _historySize: 240
    property var    _voltHist:  []
    property var    _ampHist:   []
    property var    _rssiHist:  []
    property string _voltPath:  ""
    property string _ampPath:   ""
    property string _ampArea:   ""
    property string _rssiPath:  ""
    /// Newest point of a line, for the dot at its end; null without a reading
    property var    _voltEnd:   null
    property var    _rssiEnd:   null

    function _clearHistory() {
        _voltHist = []; _ampHist = []; _rssiHist = []
        _voltPath = ""; _ampPath = ""; _ampArea = ""; _rssiPath = ""
        _voltEnd = null; _rssiEnd = null
    }

    function _push(list, v) {
        list.push(v)
        if (list.length > _historySize) {
            list.shift()
        }
    }

    /// Smoothed line (quadratic through the midpoints), right-aligned so the newest sample is
    /// at the right edge. NaN breaks the line. Returns { path, last } (last = newest point).
    function _curve(list, w, toY) {
        const step = w / (_historySize - 1)
        let d = ""
        let run = []
        let last = null
        const flush = () => {
            if (run.length === 1) {
                d += `M${run[0].x.toFixed(1)} ${run[0].y.toFixed(1)}`
            } else if (run.length > 1) {
                d += `M${run[0].x.toFixed(1)} ${run[0].y.toFixed(1)}`
                for (let i = 1; i < run.length - 1; i++) {
                    const mx = (run[i].x + run[i + 1].x) / 2, my = (run[i].y + run[i + 1].y) / 2
                    d += `Q${run[i].x.toFixed(1)} ${run[i].y.toFixed(1)} ${mx.toFixed(1)} ${my.toFixed(1)}`
                }
                const e = run[run.length - 1]
                d += `L${e.x.toFixed(1)} ${e.y.toFixed(1)}`
            }
            run = []
        }
        for (let i = 0; i < list.length; i++) {
            const v = list[i]
            if (isNaN(v)) {
                flush()
                last = null
                continue
            }
            last = Qt.point(w - (list.length - 1 - i) * step, toY(v))
            run.push(last)
        }
        flush()
        return { path: d, last: last }
    }

    function _sampleHistory() {
        _push(_voltHist, _volt)
        _push(_ampHist, _amp)
        _push(_rssiHist, _rcValid ? vehicle.rcRSSI.rawValue : NaN)
        if (!panel.visible) {
            return
        }
        const w = _innerWidth
        const h = 64 * _k

        let lo = Infinity, hi = -Infinity
        for (const v of _voltHist) {
            if (!isNaN(v)) { lo = Math.min(lo, v); hi = Math.max(hi, v) }
        }
        if (hi - lo < 0.5) {
            const mid = (hi + lo) / 2
            lo = mid - 0.25; hi = mid + 0.25
        }
        const vy = (v) => 2 + (1 - (v - lo) / (hi - lo)) * 22 * _k
        const volt = isFinite(lo) ? _curve(_voltHist, w, vy) : { path: "", last: null }
        _voltPath = volt.path
        _voltEnd = volt.last

        let amax = 1
        for (const a of _ampHist) {
            if (!isNaN(a)) { amax = Math.max(amax, a) }
        }
        const ay = (a) => h - 1 - a / amax * 30 * _k
        _ampPath = _curve(_ampHist, w, ay).path
        // Area under the newest unbroken run only; a gap would close the shape wrongly
        let first = _ampHist.length
        while (first > 0 && !isNaN(_ampHist[first - 1])) { first-- }
        const run = _ampHist.slice(first)
        if (run.length > 1) {
            const step = w / (_historySize - 1)
            const x0 = w - (run.length - 1) * step
            _ampArea = _curve(run, w, ay).path + `L${w} ${h}L${x0.toFixed(1)} ${h}Z`
        } else {
            _ampArea = ""
        }

        const rssi = _curve(_rssiHist, w, (r) => 3 + (1 - r / 100) * 24 * _k)
        _rssiPath = rssi.path
        _rssiEnd = rssi.last
    }

    Timer {
        interval:       500
        repeat:         true
        running:        !!panel.vehicle
        triggeredOnStart: true
        onTriggered:    panel._sampleHistory()
    }

    // ======================================================================
    // Parts
    // ======================================================================

    component Section: ColumnLayout {
        property string title:  ""
        property bool   first:  false
        default property alias content: inner.data

        Layout.fillWidth:       true
        spacing:                0

        Rectangle {
            visible:            !parent.first
            Layout.fillWidth:   true
            Layout.preferredHeight: 1
            color:              "#21FFFFFF"
        }
        Text {
            Layout.topMargin:       parent.first ? 0 : Math.round(16 * panel._k)
            Layout.bottomMargin:    Math.round(5 * panel._k)
            text:                   parent.title
            color:                  Theme.textPrimary
            font.family:            Theme.fontFamilyUi
            font.pixelSize:         panel._fTitle
            font.weight:            Font.DemiBold
            Accessible.role:        Accessible.Heading
        }
        ColumnLayout {
            id:                     inner
            Layout.fillWidth:       true
            Layout.bottomMargin:    Math.round(15 * panel._k)
            spacing:                0
        }
    }

    /// One motor: a 280° ring with the output in percent, the motor number below.
    component MotorRing: Item {
        id: mr
        property int    motorIndex: 0
        property real   radius:     30

        readonly property int  _n:      motorIndex < panel._motorMap.length ? panel._motorMap[motorIndex].n : 0
        readonly property real _pct:    motorIndex < panel._motorPercent.length ? panel._motorPercent[motorIndex] : NaN
        readonly property int  _rpm:    motorIndex < panel._motorRpm.length ? panel._motorRpm[motorIndex] : -1
        readonly property bool _armed:  !!panel.vehicle && panel.vehicle.armed
        /// Near saturation the controller has no headroom left on this motor
        readonly property color _color: isNaN(_pct) ? Theme.textDisabled
                                        : _armed && _pct >= 98 ? Theme.danger
                                        : _armed && _pct >= 90 ? Theme.warning : Theme.textPrimary

        width:  radius * 2 + 8
        height: width

        Accessible.role:    Accessible.Indicator
        Accessible.name:    "M" + _n + ": " + (isNaN(_pct) ? qsTr("no data") : Math.round(_pct) + " %")

        Shape {
            anchors.fill:           parent
            preferredRendererType:  Shape.CurveRenderer
            ShapePath {
                strokeColor:    Theme.meterTrack
                strokeWidth:    4 * panel._k
                fillColor:      "transparent"
                capStyle:       ShapePath.RoundCap
                PathAngleArc {
                    centerX: mr.width / 2; centerY: mr.height / 2
                    radiusX: mr.radius; radiusY: mr.radius
                    startAngle: 130; sweepAngle: 280
                }
            }
            ShapePath {
                strokeColor:    isNaN(mr._pct) || mr._pct < 0.5 ? "transparent" : mr._color
                strokeWidth:    4 * panel._k
                fillColor:      "transparent"
                capStyle:       ShapePath.RoundCap
                PathAngleArc {
                    centerX: mr.width / 2; centerY: mr.height / 2
                    radiusX: mr.radius; radiusY: mr.radius
                    startAngle: 130; sweepAngle: isNaN(mr._pct) ? 0 : 280 * mr._pct / 100
                }
            }
        }
        Text {
            anchors.horizontalCenter:   parent.horizontalCenter
            anchors.verticalCenter:     parent.verticalCenter
            anchors.verticalCenterOffset: -1
            text:           isNaN(mr._pct) ? Theme.emptyValue : Math.round(mr._pct)
            color:          mr._color
            font.family:    Theme.fontFamilyUi
            font.pixelSize: Math.round(20 * panel._k * mr.radius / 30)
            font.weight:    Font.Medium
            font.features:  { "tnum": 1 }
        }
        Text {
            anchors.horizontalCenter:   parent.horizontalCenter
            y:              parent.height / 2 + mr.radius * 0.62
            text:           mr._rpm > 0 ? mr._rpm + " rpm" : "M" + mr._n
            color:          Theme.textOnGlassQuiet
            font.family:    Theme.fontFamilyUi
            font.pixelSize: Math.round(11.5 * panel._k)
            font.weight:    Font.Medium
        }
    }

    component BigValue: ColumnLayout {
        property string value:      Theme.emptyValue
        property string unit:       ""
        property string label:      ""
        property color  valueColor: value === Theme.emptyValue ? Theme.textDisabled : Theme.textPrimary
        spacing: 1

        Row {
            spacing: 3
            Text {
                id:             bigText
                text:           parent.parent.value
                color:          parent.parent.valueColor
                font.family:    Theme.fontFamilyUi
                font.pixelSize: panel._fBig
                font.weight:    Font.Medium
                font.features:  { "tnum": 1 }
            }
            Text {
                anchors.baseline:   bigText.baseline
                visible:            parent.parent.value !== Theme.emptyValue
                text:               parent.parent.unit
                color:              Theme.textOnGlass
                font.family:        Theme.fontFamilyUi
                font.pixelSize:     panel._fUnit
            }
        }
        Text {
            text:           parent.label
            color:          Theme.textOnGlassQuiet
            font.family:    Theme.fontFamilyUi
            font.pixelSize: Math.max(12, Math.round(12 * panel._k))
        }
    }

    /// Label, a bar with the warning mark, and the value. White below warnAt, amber from
    /// warnAt, red with a "!" badge from critAt. EKF ratios: 1.0 = measurement rejected.
    component MeterRow: RowLayout {
        id: meter
        property string label:      ""
        property real   value:      NaN
        property real   max:        1.0
        property real   warnAt:     0.5
        property real   critAt:     0.8
        property int    decimals:   2

        readonly property color _color: isNaN(value) ? Theme.textDisabled
                                        : value >= critAt ? Theme.danger
                                        : value >= warnAt ? Theme.warning : Theme.textPrimary

        Layout.fillWidth:       true
        Layout.preferredHeight: Math.round(25 * panel._k)
        spacing:                Math.round(8 * panel._k)

        Accessible.role:    Accessible.Indicator
        Accessible.name:    label + ": " + (isNaN(value) ? qsTr("no data") : value.toFixed(decimals))

        Text {
            Layout.preferredWidth:  Math.round(84 * panel._k)
            text:                   meter.label
            color:                  Theme.textOnGlass
            font.family:            Theme.fontFamilyUi
            font.pixelSize:         panel._fLabel
            elide:                  Text.ElideRight
        }
        Item {
            id:                     track
            Layout.fillWidth:       true
            Layout.preferredHeight: 12
            Rectangle {
                y:          4
                width:      parent.width
                height:     4
                radius:     2
                color:      Theme.meterTrack
            }
            Rectangle {
                y:          4
                width:      isNaN(meter.value) ? 0 : Math.max(4, parent.width * Math.min(1, meter.value / meter.max))
                height:     4
                radius:     2
                color:      meter._color
                visible:    !isNaN(meter.value)
            }
            // Where the warning starts
            Rectangle {
                x:          parent.width * meter.warnAt / meter.max - width / 2
                y:          1
                width:      1.5
                height:     10
                color:      Theme.warning
            }
        }
        Row {
            Layout.preferredWidth:  Math.round(58 * panel._k)
            layoutDirection:        Qt.RightToLeft
            spacing:                4
            Text {
                text:           isNaN(meter.value) ? Theme.emptyValue : meter.value.toFixed(meter.decimals)
                color:          meter._color
                font.family:    Theme.fontFamilyUi
                font.pixelSize: panel._fValue
                font.weight:    Font.Medium
                font.features:  { "tnum": 1 }
            }
            Rectangle {
                visible:                !isNaN(meter.value) && meter.value >= meter.critAt
                anchors.verticalCenter: parent.verticalCenter
                width:                  14
                height:                 14
                radius:                 7
                color:                  Theme.danger
                Text {
                    anchors.centerIn:   parent
                    text:               "!"
                    color:              "#FFFFFF"
                    font.pixelSize:     11
                    font.bold:          true
                }
            }
        }
    }

    /// Newest sample of a chart line
    component EndDot: Rectangle {
        property var point: null
        visible:    !!point
        width:      6.4
        height:     width
        radius:     width / 2
        color:      Theme.textPrimary
        x:          point ? point.x - width / 2 : 0
        y:          point ? point.y - height / 2 : 0
    }

    component LinkValue: Text {
        property bool valid:    true
        property bool warn:     false
        color:          !valid ? Theme.textDisabled : warn ? Theme.warning : Theme.textPrimary
        font.family:    Theme.fontFamilyUi
        font.pixelSize: panel._fLabel
        font.weight:    Font.Medium
        font.features:  { "tnum": 1 }
    }
}
