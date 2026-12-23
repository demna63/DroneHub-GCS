/****************************************************************************
 * DroneHub GCS — Fly View custom HUD overlay.
 *
 * QGC core-ის FlyViewCustomLayer.qml override (interceptor გადაამისამართებს:
 *   qrc:/qml/QGroundControl/FlightDisplay/FlyViewCustomLayer.qml
 *   → qrc:/Custom/qml/QGroundControl/FlightDisplay/FlyViewCustomLayer.qml).
 *
 * კონტრაქტი (არ ვცვლით): property parentToolInsets / totalToolInsets / mapControl.
 * სტატუსი — მხოლოდ QGC toolbar-ში (dedup); HUD აჩვენებს მხოლოდ ტელემეტრიას.
 ****************************************************************************/

import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import QtQuick.Effects
import QtCore

import QGroundControl
import QGroundControl.Controls
import QGroundControl.FlyView
import QGroundControl.FlightMap

Item {
    id: _root

    property var parentToolInsets
    property var totalToolInsets:   _toolInsets
    property var mapControl

    /// Distance from the layer's bottom edge to the bottom of the HUD dock. FlyView sets
    /// it to the PiP margin so the dock and the collapsed video/map PiP share a baseline.
    property real dockBottomMargin: _bottomSafe
    /// Height of the dock in the collapsed (compact, non-edit) state — FlyView sizes the
    /// PiP from it so both read as one row. 0 until first layout.
    property real hudCompactDockHeight: 0
    /// Corner radius of the HUD dock — FlyView rounds the PiP with the same value.
    readonly property real hudCornerRadius: _t.radiusLg

    Settings {
        id: _flyViewPrefs
        category: "DroneHub/FlyView"
        property bool   flyHudExpanded: false
        property bool   flyToolStripExpanded: true
        property bool   flyCameraPanelExpanded: true
        // Operator-configurable HUD metrics — comma-separated keys (see
        // _metricCatalog). Edited in-place via the HUD pencil button.
        property string compactMetricKeys:  "altitude,groundSpeed,battery,satellites"
        property string expandedMetricKeys: "distanceToHome,amsl,climbRate,airSpeed,flightTime,voltage,current,timeRemaining,temperature,wind"
    }

    property bool _hudEditMode: false

    /// Phones / short landscape windows: the desktop-sized HUD (fixed 100–128 px dials,
    /// 28 px values) took half the screen height on a phone. Scale the whole HUD by the
    /// available height; desktop windows taller than 640 px stay at 1.0 (unchanged).
    /// Test on desktop with `--fake-mobile` and a ~900×410 window.
    readonly property bool _compactUi:  ScreenTools.isMobile || ScreenTools.isFakeMobile || height < 560
    readonly property real _uiScale:    _compactUi ? Math.max(0.55, Math.min(1.0, height / 640)) : 1.0
    /// Text shrinks less than geometry so labels stay readable.
    readonly property real _fontScale:  Math.max(0.72, _uiScale)
    /// Upper bound for the expanded/edit card so it never runs off the top of the screen.
    readonly property real _maxCardHeight: Math.max(_t.spacingUnit * 12,
                                                   height - _cardTopInset - _dockReservedHeight - _margin * 2)
    /// Only chrome above the *center* column constrains the card (the HUD sits right of the
    /// PiP/tool strip, so their left-edge insets don't apply).
    readonly property real _cardTopInset: parentToolInsets ? Math.max(parentToolInsets.topEdgeCenterInset, _margin) : _margin
    /// On short screens the attitude/compass row is hidden while the telemetry card is
    /// open, so the card gets the vertical space instead of a 60 px scroll window.
    readonly property bool _hideInstruments: _compactUi && (_hudExpanded || _hudEditMode)
    readonly property real _dockReservedHeight: compactContainer.height + _t.spacingUnit * 5
                                                + (_hideInstruments ? 0 : _instrumentSize + _t.spacingUnit * 2)

    // Inline tokens — FlyViewCustomLayer compiles into FlightDisplayModule (qmlcache);
    // must not import Custom module (loads before engine import paths are ready).
    readonly property QtObject _t: QtObject {
        readonly property color brandPrimary:       "#0A84FF"
        readonly property color telemetryAccent:    "#64D2FF"
        readonly property color hudGlass:           "#28000000"
        readonly property color hudGlassStrong:     "#D9151820"   // telemetry card over map — readable scrim
        readonly property color hudMetricPlate:     "#C8151820"   // compact HUD metric cells over map
        readonly property color hudBorder:          "#55FFFFFF"
        readonly property color instrumentGlass:    "#18000000"
        readonly property color instrumentBorder:   "#66FFFFFF"
        // Frosted glass (iOS-style). The tint alpha is set so that secondary text stays
        // ≥ 4.5:1 over a light OSM map (measured: 0x59 gave 1.7:1 for textSecondary).
        readonly property color glassTint:          "#C8151820"   // metric plates / instruments
        readonly property color glassTintStrong:    "#D9151820"   // expanded telemetry card
        readonly property color glassEdge:          "#40FFFFFF"   // hairline highlight edge
        readonly property color glassSheen:         "#1FFFFFFF"   // top reflection
        readonly property real  glassBlurPad:       24            // px sampled outside the plate (no dark blur edges)
        readonly property color glassDockFallback:  "#B3151820"   // dock over video / no live blur
        readonly property color glassDivider:       "#26FFFFFF"   // hairlines inside the HUD dock
        readonly property color textPrimary:        "#FFFFFF"
        readonly property color textSecondary:      "#D0D8E4"
        readonly property color textDisabled:       "#9AA6B8"
        readonly property color safeOk:             "#30D158"
        readonly property color safeWarn:           "#FF9F0A"
        readonly property color safeCrit:           "#FF453A"
        readonly property color textOutline:        "#CC000000"
        readonly property real  radiusSm:           6
        readonly property real  radiusMd:           12
        readonly property real  radiusLg:           18
        readonly property real  spacingUnit:        8 * _root._uiScale
        readonly property int   motionPanel:        200
        readonly property real  instrumentSizeCompact:  100 * Math.max(0.72, _root._uiScale)
        readonly property real  instrumentSizeExpanded: 128 * Math.max(0.72, _root._uiScale)
        // HUD compact row — mirror Custom/Theme.qml (qmlcache cannot import Custom).
        readonly property real  hudMetricCellWidthEm:       12.5
        readonly property real  hudMetricColumnGapUnits:     1.5
        readonly property real  hudCompactWidthPadUnits:     2.0
        readonly property real  hudExpandedMaxWidthEm:      58
        readonly property int   hudMetricLabelMaxLines:      2
        readonly property real  hudMetricLabelLineHeight:  1.05
        readonly property string fontFamily:        "Noto Sans Georgian"
        readonly property string fontFamilyNumeric: ScreenTools.normalFontFamily
        // Floors keep labels legible on phones (12 px ≈ 7.9 px before the clamp).
        readonly property real  fontHero:           Math.max(24, 24 * _root._fontScale)
        readonly property real  fontBody:           Math.max(17, 17 * _root._fontScale)
        readonly property real  fontCaption:        Math.max(13, 13 * _root._fontScale)
        readonly property real  fontMicro:          Math.max(13, 13 * _root._fontScale)
        readonly property string emptyValue:        "—"
    }

    property var  _activeVehicle:   QGroundControl.multiVehicleManager.activeVehicle
    property var  _battery:         (_activeVehicle && _activeVehicle.batteries.count > 0)
                                        ? _activeVehicle.batteries.get(0) : null
    property var  _missionController: globals.planMasterControllerFlyView
                                        ? globals.planMasterControllerFlyView.missionController
                                        : null
    property bool _hasVehicle:      _activeVehicle !== null
    property bool _hudExpanded:     _flyViewPrefs.flyHudExpanded
    /// Minimum touch hit-area (px). Visuals may be smaller on phones; the tappable area is not.
    readonly property real _minTouchSize: 44

    // ---- Open/collapse clock ----
    // Width, x, card height, opacity and the dials are all pure functions of this one
    // value. Separate Behaviors drifted apart (x chased a width that was itself moving).
    property real _openProgress:    (_hudExpanded || _hudEditMode) ? 1 : 0
    Behavior on _openProgress { NumberAnimation { duration: _t.motionPanel; easing.type: Easing.OutCubic } }
    /// Same clock for the taller picker row of the edit mode.
    property real _editProgress:    _hudEditMode ? 1 : 0
    Behavior on _editProgress { NumberAnimation { duration: _t.motionPanel; easing.type: Easing.OutCubic } }
    /// 1 = dials fully shown. Only short screens trade the dials for the open card.
    readonly property real _instrumentReveal: _compactUi ? 1 - _openProgress : 1

    function _lerp(from, to, progress) {
        return from + (to - from) * progress
    }

    property real _margin:          ScreenTools.defaultFontPixelHeight
    property real _bottomSafe:      _margin + (Qt.platform.os === "osx" ? _margin * 0.75 : 0)
    property real _metricCellWidth: ScreenTools.defaultFontPixelWidth * _t.hudMetricCellWidthEm * _fontScale
    property real _metricColumnGap: _t.spacingUnit * _t.hudMetricColumnGapUnits
    property real _instrumentSize:  _t.instrumentSizeCompact
    property real _hudCompactWidth: Math.max(
        _metricCellWidth * 4 + _metricColumnGap * 3 + _t.spacingUnit * _t.hudCompactWidthPadUnits,
        _instrumentSize * 2 + _t.spacingUnit * 6 + 12)

    function _factValue(fact) {
        if (!fact || fact.rawValue === undefined) {
            return _t.emptyValue
        }
        return fact.valueString
    }

    function _factWithUnit(fact, unit) {
        var value = _factValue(fact)
        return value === _t.emptyValue ? value : value + unit
    }

    function _normalizeHeading(deg) {
        if (deg === undefined || isNaN(deg)) {
            return NaN
        }
        var h = deg % 360
        return h < 0 ? h + 360 : h
    }

    function _headingRounded(fact) {
        if (!fact || fact.rawValue === undefined || isNaN(fact.rawValue)) {
            return NaN
        }
        return Math.round(_normalizeHeading(fact.rawValue))
    }

    function _headingLabel(fact) {
        var deg = _headingRounded(fact)
        return isNaN(deg) ? _t.emptyValue : (deg + "°")
    }

    /// MAVLink attitude yaw — true heading (NED / geographic north), not magnetic.
    function _trueHeadingDeg() {
        return _headingRounded(_activeVehicle ? _activeVehicle.heading : null)
    }

    /// WMM declination via CustomPlugin (PX4 world_magnetic_model — same tables as FC geo_lookup).
    function _declinationDeg() {
        if (!_activeVehicle) {
            return NaN
        }
        var lat = _activeVehicle.gps.lat.rawValue
        var lon = _activeVehicle.gps.lon.rawValue
        if (isNaN(lat) || isNaN(lon)) {
            return NaN
        }
        var dec = QGroundControl.corePlugin.magneticDeclination(lat, lon)
        return (dec === undefined || isNaN(dec)) ? NaN : dec
    }

    /// Magnetic heading = true heading − declination (east-positive WMM convention).
    function _magneticHeadingDeg() {
        var trueH = _trueHeadingDeg()
        var dec = _declinationDeg()
        if (isNaN(trueH)) {
            return NaN
        }
        if (isNaN(dec)) {
            return trueH
        }
        return Math.round(_normalizeHeading(trueH - dec))
    }

    function _magneticHeadingLabel() {
        var deg = _magneticHeadingDeg()
        return isNaN(deg) ? _t.emptyValue : (deg + "°")
    }

    function _trueHeadingLabel() {
        var deg = _trueHeadingDeg()
        return isNaN(deg) ? _t.emptyValue : (deg + "°")
    }

    function _mgrsText() {
        if (!_activeVehicle || _gpsLock() < 2) {
            return _t.emptyValue
        }
        var mgrs = _activeVehicle.gps.mgrs
        if (!mgrs || mgrs.valueString === undefined || mgrs.valueString === "") {
            return _t.emptyValue
        }
        return mgrs.valueString
    }

    function _gpsPositionVisible() {
        return _activeVehicle && _gpsLock() >= 2
    }

    function _coordText(fact, decimals) {
        if (!fact || fact.rawValue === undefined || isNaN(fact.rawValue)) {
            return _t.emptyValue
        }
        return fact.rawValue.toFixed(decimals !== undefined ? decimals : 5) + "°"
    }

    function _hdopText() {
        if (!_activeVehicle || _activeVehicle.gps.hdop.rawValue === undefined
                || isNaN(_activeVehicle.gps.hdop.rawValue)) {
            return _t.emptyValue
        }
        return _activeVehicle.gps.hdop.valueString
    }

    function _batteryVoltageText() {
        var volts = _factValue(_battery ? _battery.voltage : null)
        return volts === _t.emptyValue ? volts : volts + " V"
    }

    function _batteryTimeRemainingText() {
        if (!_battery) {
            return _t.emptyValue
        }
        var label = _factValue(_battery.timeRemainingStr)
        if (label !== _t.emptyValue && label !== "") {
            return label
        }
        return _factValue(_battery.timeRemaining)
    }

    function _windText() {
        if (!_activeVehicle) {
            return _t.emptyValue
        }
        var dir = _headingRounded(_activeVehicle.wind.direction)
        var spd = _factValue(_activeVehicle.wind.speed)
        if (isNaN(dir) && spd === _t.emptyValue) {
            return _t.emptyValue
        }
        if (isNaN(dir)) {
            return _factWithUnit(_activeVehicle.wind.speed, " m/s")
        }
        if (spd === _t.emptyValue) {
            return dir + "°"
        }
        return dir + "° · " + spd + " m/s"
    }

    function _missionActive() {
        return _activeVehicle
                && _activeVehicle.armed
                && _activeVehicle.flightMode === _activeVehicle.missionFlightMode
    }

    function _hasMissionWpTelemetry() {
        if (!_activeVehicle) {
            return false
        }
        var dist = _activeVehicle.distanceToNextWP
        if (dist && dist.rawValue !== undefined && !isNaN(dist.rawValue) && dist.rawValue >= 0) {
            return true
        }
        var hdg = _activeVehicle.headingToNextWP
        return hdg && hdg.rawValue !== undefined && !isNaN(hdg.rawValue)
    }

    function _missionNavVisible() {
        if (!_activeVehicle || !_activeVehicle.armed) {
            return false
        }
        if (_missionActive()) {
            return _missionController ? _missionController.missionItemCount > 0 : true
        }
        return _hasMissionWpTelemetry()
    }

    function _valueColor(hasData) {
        if (!_hasVehicle || !hasData) {
            return _t.textDisabled
        }
        return _t.textPrimary
    }

    function _batteryPercent() {
        if (!_battery || _battery.percentRemaining.rawValue === undefined
                || isNaN(_battery.percentRemaining.rawValue)) {
            return NaN
        }
        return _battery.percentRemaining.rawValue
    }

    function _batteryColor() {
        var pct = _batteryPercent()
        if (_hasVehicle && _battery && _battery.voltage.rawValue < 0.5) {
            return _t.safeCrit      // no pack connected; NaN (unknown voltage) compares false
        }
        if (!_hasVehicle || isNaN(pct)) {
            return _t.textDisabled
        }
        if (_battery.chargeState && !isNaN(_battery.chargeState.rawValue)) {
            var cs = _battery.chargeState.rawValue
            if (cs === 3) {
                return _t.safeWarn
            }
            if (cs >= 4) {
                return _t.safeCrit
            }
        }
        if (pct > 50) {
            return _t.safeOk
        }
        if (pct > 25) {
            return _t.safeWarn
        }
        return _t.safeCrit
    }

    function _gpsSatCount() {
        if (!_activeVehicle || _activeVehicle.gps.count.rawValue === undefined
                || isNaN(_activeVehicle.gps.count.rawValue)) {
            return NaN
        }
        return _activeVehicle.gps.count.rawValue
    }

    function _gpsLock() {
        if (!_activeVehicle || _activeVehicle.gps.lock.rawValue === undefined) {
            return 0
        }
        return _activeVehicle.gps.lock.rawValue
    }

    function _gpsColor() {
        if (!_hasVehicle) {
            return _t.textDisabled
        }
        var lock = _gpsLock()
        var count = _gpsSatCount()
        if (lock <= 1 || (!isNaN(count) && count < 4)) {
            return _t.safeCrit
        }
        if (lock === 2 || (!isNaN(count) && count < 8)) {
            return _t.safeWarn
        }
        if (_activeVehicle.gps.hdop
                && !isNaN(_activeVehicle.gps.hdop.rawValue)
                && _activeVehicle.gps.hdop.rawValue > 2.0) {
            return _t.safeWarn
        }
        return _t.safeOk
    }

    // ---- Configurable compact HUD metrics ----
    // Catalog of metrics the operator can place in the compact row. Each value
    // reuses the telemetry helpers above; label is shown in the cell + picker.
    readonly property var _metricCatalog: [
        { key: "altitude",       label: qsTr("Altitude"),       icon: "height" },
        { key: "amsl",           label: qsTr("AMSL"),           icon: "mountain" },
        { key: "groundSpeed",    label: qsTr("Speed"),          icon: "speed" },
        { key: "airSpeed",       label: qsTr("Air Speed"),      icon: "speed" },
        { key: "climbRate",      label: qsTr("Climb Rate"),     icon: "height" },
        { key: "distanceToHome", label: qsTr("Distance"),       icon: "home" },
        { key: "flightTime",     label: qsTr("Flight Time"),    icon: "clock" },
        { key: "heading",        label: qsTr("Heading"),        icon: "radar" },
        { key: "battery",        label: qsTr("Battery"),        icon: "battery" },
        { key: "voltage",        label: qsTr("Voltage"),        icon: "battery" },
        { key: "current",        label: qsTr("Current"),        icon: "battery" },
        { key: "timeRemaining",  label: qsTr("Time Remaining"), icon: "clock" },
        { key: "temperature",    label: qsTr("Temperature"),    icon: "temp" },
        { key: "wind",           label: qsTr("Wind"),           icon: "radar" },
        { key: "satellites",     label: qsTr("Satellites"),     icon: "satellite" },
        { key: "hdop",           label: qsTr("HDOP"),           icon: "satellite" },
        { key: "rcRssi",         label: qsTr("RC RSSI"),        icon: "radar" },
        { key: "telemetryRssi",  label: qsTr("Telemetry"),      icon: "radar" }
    ]
    readonly property var _catalogLabels: _metricCatalog.map(function(m) { return m.label })

    function _splitKeys(s) { return (s && s.length) ? s.split(",") : [] }
    property var _compactKeys: _splitKeys(_flyViewPrefs.compactMetricKeys)

    function _catalogIndexOf(key) {
        for (var i = 0; i < _metricCatalog.length; ++i) {
            if (_metricCatalog[i].key === key) return i
        }
        return 0
    }
    function _metricLabel(key) { return _metricCatalog[_catalogIndexOf(key)].label }
    function _metricIcon(key)  { return _metricCatalog[_catalogIndexOf(key)].icon }

    function _metricValue(key) {
        var v = _activeVehicle
        switch (key) {
        case "altitude":       return _factWithUnit(v ? v.altitudeRelative : null, " m")
        case "amsl":           return _factWithUnit(v ? v.altitudeAMSL : null, " m")
        case "groundSpeed":    return _factWithUnit(v ? v.groundSpeed : null, " m/s")
        case "airSpeed":       return _factWithUnit(v ? v.airSpeed : null, " m/s")
        case "climbRate":      return _factWithUnit(v ? v.climbRate : null, " m/s")
        case "distanceToHome": return _factWithUnit(v ? v.distanceToHome : null, " m")
        case "flightTime":     return _factValue(v ? v.flightTime : null)
        case "heading":        return _trueHeadingLabel()
        case "battery": {
            var p = _factValue(_battery ? _battery.percentRemaining : null)
            return p === _t.emptyValue ? p : p + "%"
        }
        case "voltage":        return _batteryVoltageText()
        case "current": {
            var a = _factValue(_battery ? _battery.current : null)
            return a === _t.emptyValue ? a : a + " A"
        }
        case "timeRemaining":  return _batteryTimeRemainingText()
        case "temperature": {
            var t = _factValue(_battery ? _battery.temperature : null)
            return t === _t.emptyValue ? t : t + "°C"
        }
        case "wind":           return _windText()
        case "satellites":     return _factValue(v ? v.gps.count : null)
        case "hdop":           return _hdopText()
        case "rcRssi": {
            if (!_activeVehicle || _activeVehicle.rcRSSI.rawValue === undefined) return _t.emptyValue
            var rc = _activeVehicle.rcRSSI.rawValue
            return (rc >= 0 && rc <= 100) ? rc + "%" : _t.emptyValue
        }
        case "telemetryRssi": {
            if (!_activeVehicle || !_activeVehicle.radioStatus || !_activeVehicle.radioStatus.lrssi) return _t.emptyValue
            var dbm = _activeVehicle.radioStatus.lrssi.rawValue
            return (dbm !== undefined && !isNaN(dbm) && dbm !== 0) ? dbm + " dBm" : _t.emptyValue
        }
        }
        return _t.emptyValue
    }

    /// Facts without a reading format as "–", "--.--" or "--:--:--", not as an empty string.
    function _hasReading(text) {
        return /[0-9]/.test(text)
    }

    function _metricColor(key) {
        if (!_hasReading(_metricValue(key))) {
            // No pack connected reads as a fault, any other missing value as "no data"
            return (key === "battery" && _batteryColor() == _t.safeCrit) ? _t.safeCrit : _t.textDisabled
        }
        switch (key) {
        case "battery":
        case "voltage":
        case "timeRemaining":
            return _batteryColor()
        case "satellites":
        case "hdop":
            return _gpsColor()
        case "rcRssi": {
            if (!_activeVehicle || _activeVehicle.rcRSSI.rawValue === undefined) return _t.textDisabled
            var rc = _activeVehicle.rcRSSI.rawValue
            if (rc < 0 || rc > 100) return _t.textDisabled
            if (rc < 30) return _t.safeCrit
            if (rc < 60) return _t.safeWarn
            return _t.safeOk
        }
        case "telemetryRssi": {
            if (!_activeVehicle || !_activeVehicle.radioStatus || !_activeVehicle.radioStatus.lrssi) return _t.textDisabled
            var dbm = _activeVehicle.radioStatus.lrssi.rawValue
            if (dbm === undefined || isNaN(dbm) || dbm === 0) return _t.textDisabled
            if (dbm < -95) return _t.safeCrit
            if (dbm < -85) return _t.safeWarn
            return _t.safeOk
        }
        case "temperature":
            return (_hasVehicle && _battery && _battery.temperature.rawValue !== undefined)
                    ? _t.telemetryAccent : _t.textDisabled
        }
        return _valueColor(_metricValue(key) !== _t.emptyValue)
    }

    function _setCompactKey(index, key) {
        var arr = _compactKeys.slice()
        arr[index] = key
        _flyViewPrefs.compactMetricKeys = arr.join(",")
    }
    function _addCompactSlot() {
        var arr = _compactKeys.slice()
        if (arr.length < 6) {
            arr.push("airSpeed")
            _flyViewPrefs.compactMetricKeys = arr.join(",")
        }
    }
    function _removeCompactSlot(index) {
        var arr = _compactKeys.slice()
        if (arr.length > 1) {
            arr.splice(index, 1)
            _flyViewPrefs.compactMetricKeys = arr.join(",")
        }
    }

    // Expanded card telemetry grid — same catalog, separate persisted list.
    property var _expandedKeys: _splitKeys(_flyViewPrefs.expandedMetricKeys)
    function _setExpandedKey(index, key) {
        var arr = _expandedKeys.slice()
        arr[index] = key
        _flyViewPrefs.expandedMetricKeys = arr.join(",")
    }
    function _addExpandedSlot() {
        var arr = _expandedKeys.slice()
        if (arr.length < 12) {
            arr.push("heading")
            _flyViewPrefs.expandedMetricKeys = arr.join(",")
        }
    }
    function _removeExpandedSlot(index) {
        var arr = _expandedKeys.slice()
        if (arr.length > 1) {
            arr.splice(index, 1)
            _flyViewPrefs.expandedMetricKeys = arr.join(",")
        }
    }

    // ---- Reusable HUD components ----

    // Dark-themed combo for the HUD metric picker (default style is light).
    component HudComboBox: ComboBox {
        id: combo
        font.family:    _t.fontFamily
        font.pixelSize: _t.fontCaption
        // spacingUnit shrinks with _uiScale on phones (down to ~18 px); keep a touch-size floor.
        implicitHeight: Math.max(_t.spacingUnit * 4, ScreenTools.isMobile ? _root._minTouchSize : 0)

        background: Rectangle {
            radius:       _t.radiusSm
            color:        _t.hudMetricPlate
            border.width: 1
            border.color: (combo.pressed || combo.popup.visible) ? _t.brandPrimary : _t.hudBorder
        }

        contentItem: Text {
            leftPadding:        _t.spacingUnit * 0.6
            rightPadding:       combo.indicator.width + _t.spacingUnit * 0.4
            text:               combo.displayText
            color:              _t.textPrimary
            font:               combo.font
            elide:              Text.ElideRight
            verticalAlignment:  Text.AlignVCenter
        }

        indicator: Canvas {
            x:      combo.width - width - _t.spacingUnit * 0.5
            y:      (combo.height - height) / 2
            width:  9
            height: 6
            Connections { target: combo; function onPressedChanged() { combo.indicator.requestPaint() } }
            onPaint: {
                var ctx = getContext("2d")
                ctx.reset()
                ctx.fillStyle = _t.textSecondary
                ctx.beginPath()
                ctx.moveTo(0, 0)
                ctx.lineTo(width, 0)
                ctx.lineTo(width / 2, height)
                ctx.closePath()
                ctx.fill()
            }
        }

        popup: Popup {
            y:              combo.height + 2
            // Wider than the (narrow) cell so the full metric labels are readable.
            width:          Math.max(combo.width, _metricCellWidth * 1.7)
            implicitHeight: Math.min(contentItem.implicitHeight + 2, 280)
            padding:        1

            background: Rectangle {
                radius:       _t.radiusSm
                color:        _t.hudGlassStrong
                border.width: 1
                border.color: _t.hudBorder
            }

            contentItem: ListView {
                clip:           true
                implicitHeight: contentHeight
                model:          combo.popup.visible ? combo.delegateModel : null
                currentIndex:   combo.highlightedIndex
                ScrollIndicator.vertical: ScrollIndicator { }
            }
        }

        delegate: ItemDelegate {
            width:          ListView.view ? ListView.view.width : combo.width
            height:         Math.max(_t.spacingUnit * 3.5, ScreenTools.isMobile ? _root._minTouchSize : 0)
            highlighted:    combo.highlightedIndex === index
            contentItem: Text {
                text:               modelData
                color:              _t.textPrimary
                font:               combo.font
                elide:              Text.ElideRight
                verticalAlignment:  Text.AlignVCenter
            }
            background: Rectangle {
                color: highlighted ? "#330A84FF" : "transparent"
            }
        }
    }

    component HudIcon: Canvas {
        property string iconType: ""
        property color  iconColor: _t.textSecondary

        width:  16
        height: 16

        onIconColorChanged: requestPaint()
        onIconTypeChanged: requestPaint()

        onPaint: {
            var ctx = getContext("2d")
            ctx.reset()
            ctx.strokeStyle = iconColor
            ctx.fillStyle = iconColor
            ctx.lineWidth = 1.5
            ctx.lineCap = "round"
            ctx.lineJoin = "round"

            if (iconType === "home") {
                ctx.beginPath()
                ctx.moveTo(8, 2)
                ctx.lineTo(14, 8)
                ctx.lineTo(11, 8)
                ctx.lineTo(11, 14)
                ctx.lineTo(5, 14)
                ctx.lineTo(5, 8)
                ctx.lineTo(2, 8)
                ctx.closePath()
                ctx.stroke()
            } else if (iconType === "speed") {
                ctx.beginPath()
                ctx.arc(8, 9, 5, Math.PI, 2 * Math.PI)
                ctx.stroke()
                ctx.beginPath()
                ctx.moveTo(8, 9)
                ctx.lineTo(11, 6)
                ctx.stroke()
            } else if (iconType === "clock") {
                ctx.beginPath()
                ctx.arc(8, 8, 5, 0, 2 * Math.PI)
                ctx.stroke()
                ctx.beginPath()
                ctx.moveTo(8, 8)
                ctx.lineTo(8, 4)
                ctx.moveTo(8, 8)
                ctx.lineTo(11, 8)
                ctx.stroke()
            } else if (iconType === "battery") {
                ctx.strokeRect(3, 4, 8, 10)
                ctx.fillRect(6, 2, 2, 2)
                ctx.fillRect(5, 7, 4, 6)
            } else if (iconType === "temp") {
                ctx.beginPath()
                ctx.arc(8, 11, 2.5, 0, 2 * Math.PI)
                ctx.fill()
                ctx.beginPath()
                ctx.moveTo(6.5, 9)
                ctx.lineTo(6.5, 4)
                ctx.arc(8, 4, 1.5, Math.PI, 2 * Math.PI)
                ctx.lineTo(9.5, 9)
                ctx.stroke()
            } else if (iconType === "height") {
                ctx.beginPath()
                ctx.moveTo(8, 2)
                ctx.lineTo(8, 14)
                ctx.moveTo(5, 5)
                ctx.lineTo(8, 2)
                ctx.lineTo(11, 5)
                ctx.moveTo(5, 11)
                ctx.lineTo(8, 14)
                ctx.lineTo(11, 11)
                ctx.stroke()
            } else if (iconType === "mountain") {
                ctx.beginPath()
                ctx.moveTo(2, 14)
                ctx.lineTo(7, 5)
                ctx.lineTo(12, 14)
                ctx.moveTo(5, 14)
                ctx.lineTo(9, 8)
                ctx.lineTo(13, 14)
                ctx.stroke()
            } else if (iconType === "radar") {
                ctx.beginPath()
                ctx.arc(8, 12, 1, 0, 2 * Math.PI)
                ctx.fill()
                ctx.beginPath()
                ctx.arc(8, 12, 4, 1.25 * Math.PI, 1.75 * Math.PI)
                ctx.stroke()
                ctx.beginPath()
                ctx.arc(8, 12, 7, 1.25 * Math.PI, 1.75 * Math.PI)
                ctx.stroke()
            } else if (iconType === "satellite") {
                ctx.beginPath()
                ctx.arc(8, 8, 2, 0, 2 * Math.PI)
                ctx.fill()
                ctx.beginPath()
                ctx.moveTo(8, 2)
                ctx.lineTo(8, 5)
                ctx.moveTo(8, 11)
                ctx.lineTo(8, 14)
                ctx.moveTo(2, 8)
                ctx.lineTo(5, 8)
                ctx.moveTo(11, 8)
                ctx.lineTo(14, 8)
                ctx.stroke()
            }
        }

        Component.onCompleted: requestPaint()
    }

    // ---- Frosted glass (iOS-style) -------------------------------------------------
    /// Live blur is only meaningful when the map is the full-window item; with the video
    /// swapped to full-window (map in PiP) or on WASM (per-frame blur too costly) the
    /// plates fall back to their opaque tints.
    readonly property bool _glassAvailable: Qt.platform.os !== "wasm"
                                            && !!mapControl && !!mapControl.pipState
                                            && mapControl.pipState.state === mapControl.pipState.fullState

    /// Frosted-glass backdrop: blurred live snapshot of the map under this item, a tint,
    /// a hairline edge and a top sheen. Fill the plate with it and keep it at z: -1.
    component GlassBackdrop: Item {
        id: glass

        property real  cornerRadius:  _t.radiusLg
        property color tint:          _t.glassTint
        property color fallbackTint:  _t.hudGlassStrong
        property bool  sheen:         true

        readonly property bool _live: _root._glassAvailable && visible && width > 0 && height > 0
        readonly property real _pad:  _t.glassBlurPad

        // Map snapshot slightly larger than the plate so the blur kernel never samples
        // empty texture at the edges.
        ShaderEffectSource {
            id:         glassSrc
            x:          -glass._pad
            y:          -glass._pad
            width:      glass.width + glass._pad * 2
            height:     glass.height + glass._pad * 2
            visible:    false
            hideSource: false
            live:       glass._live
            sourceItem: glass._live ? _root.mapControl : null
            // mapToItem() is not reactive: reference the geometry it depends on so the rect
            // is recomputed on HUD expand/collapse, edit mode and window resize.
            sourceRect: {
                void(osRoot.x); void(osRoot.y); void(osRoot.width); void(osRoot.height)
                void(_root.width); void(_root.height)
                void(glass.x); void(glass.y); void(glass.width); void(glass.height)
                void(compactContainer.y); void(expandedCard.y)
                if (!glass._live) {
                    return Qt.rect(0, 0, 0, 0)
                }
                const p = glass.mapToItem(_root.mapControl, 0, 0)
                return Qt.rect(p.x - glass._pad, p.y - glass._pad, width, height)
            }
        }

        Item {
            id:             glassMask
            x:              glassSrc.x
            y:              glassSrc.y
            width:          glassSrc.width
            height:         glassSrc.height
            visible:        false
            layer.enabled:  true

            Rectangle {
                x:              glass._pad
                y:              glass._pad
                width:          glass.width
                height:         glass.height
                radius:         glass.cornerRadius
                antialiasing:   true
            }
        }

        MultiEffect {
            x:                  glassSrc.x
            y:                  glassSrc.y
            width:              glassSrc.width
            height:             glassSrc.height
            visible:            glass._live
            source:             glassSrc
            autoPaddingEnabled: false
            blurEnabled:        true
            blur:               1.0
            blurMax:            48
            blurMultiplier:     0.6
            saturation:         0.35
            brightness:         -0.06
            maskEnabled:        true
            maskSource:         glassMask
            maskThresholdMin:   0.5
            maskSpreadAtMin:    1.0
        }

        // Tint + hairline edge
        Rectangle {
            anchors.fill:   parent
            radius:         glass.cornerRadius
            color:          glass._live ? glass.tint : glass.fallbackTint
            border.width:   1
            border.color:   _t.glassEdge
            antialiasing:   true
        }

        // Top sheen
        Rectangle {
            visible:            glass.sheen
            anchors.fill:       parent
            anchors.margins:    1
            radius:             Math.max(0, glass.cornerRadius - 1)
            antialiasing:       true
            gradient: Gradient {
                GradientStop { position: 0.0;  color: _t.glassSheen }
                GradientStop { position: 0.45; color: "transparent" }
            }
        }
    }

    component FloatingMetric: Item {
        id: metricCell
        property string label: ""
        property string valueText: _t.emptyValue
        property color  valueColor: valueText === _t.emptyValue ? _t.textDisabled : _t.textPrimary
        /// Critical state — drawn as a shaped badge, so it is not carried by colour alone.
        property bool   alert: false
        /// Keyboard reachable only when the cell toggles the expanded card.
        activeFocusOnTab: togglesExpand
        property real   valueSize: _t.fontBody + 4
        property real   cellWidth: _root._metricCellWidth
        property bool   togglesExpand: false
        /// false when the metric sits inside the shared HUD dock (no separate plate).
        property bool   plate: true
        Accessible.role:        togglesExpand ? Accessible.Button : Accessible.StaticText
        Accessible.name:        label + ": " + (valueText === _t.emptyValue ? qsTr("no data") : valueText)
        Accessible.onPressAction: { if (togglesExpand) metricCell._toggleExpanded() }

        // Fixed cell width — every metric plate is identical regardless of content
        // length, so the compact row reads as one uniform unit in both HUD states.
        implicitWidth: cellWidth
        implicitHeight: metricCol.implicitHeight + _t.spacingUnit * 1.25

        GlassBackdrop {
            visible:            plate
            anchors.fill:       metricCol
            anchors.margins:    -_t.spacingUnit * 0.6
            cornerRadius:       _t.radiusMd
            tint:               _t.glassTint
            fallbackTint:       _t.hudMetricPlate
            z:                  -2
        }

        // Hover highlight (only on cells that toggle the expanded card)
        Rectangle {
            anchors.fill:       metricCol
            anchors.margins:    -_t.spacingUnit * 0.6
            radius:             _t.radiusMd
            color:              togglesExpand && metricMouse.containsMouse
                                    ? Qt.rgba(1, 1, 1, 0.10) : "transparent"
            border.width:       metricCell.activeFocus ? 2 : 0
            border.color:       _t.telemetryAccent
            z:                  -1
            Behavior on color { ColorAnimation { duration: 100 } }
        }

        // Critical-state badge: shape + "!" so the alarm reads without colour.
        Rectangle {
            visible:            metricCell.alert
            z:                  2
            anchors.top:        parent.top
            anchors.right:      parent.right
            anchors.margins:    -_t.spacingUnit * 0.6
            width:              _t.fontCaption * 1.4
            height:             width
            radius:             width / 2
            color:              _t.safeCrit

            Text {
                anchors.centerIn:   parent
                text:               "!"
                color:              _t.textPrimary
                font.family:        _t.fontFamilyNumeric
                font.pixelSize:     _t.fontCaption
                font.bold:          true
            }
        }

        ColumnLayout {
            id: metricCol
            width: parent.width
            spacing: _t.spacingUnit * 0.35

            Text {
                text: label
                color: _t.textSecondary
                font.pixelSize: _t.fontCaption
                font.family: _t.fontFamily
                font.weight: Font.Medium
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                Layout.fillWidth: true
                // Always reserve two label lines so 1-line and 2-line labels
                // produce identical cell heights (uniform plates across the row).
                Layout.preferredHeight: _t.fontCaption * 2 * _t.hudMetricLabelLineHeight
                wrapMode: Text.WordWrap
                maximumLineCount: _t.hudMetricLabelMaxLines
                lineHeight: _t.hudMetricLabelLineHeight
            }
            Text {
                text: valueText
                color: valueColor
                font.pixelSize: valueSize
                font.bold: true
                font.family: _t.fontFamilyNumeric
                horizontalAlignment: Text.AlignHCenter
                Layout.fillWidth: true
                style: Text.Outline
                styleColor: _t.textOutline
            }
        }

        function _toggleExpanded() {
            if (togglesExpand) {
                _flyViewPrefs.flyHudExpanded = !_flyViewPrefs.flyHudExpanded
            }
        }

        Keys.onReturnPressed:   _toggleExpanded()
        Keys.onSpacePressed:    _toggleExpanded()

        MouseArea {
            id:                 metricMouse
            anchors.fill:       parent
            enabled:            togglesExpand
            hoverEnabled:       togglesExpand
            cursorShape:        togglesExpand ? Qt.PointingHandCursor : Qt.ArrowCursor
            preventStealing:    true
            onClicked:          metricCell._toggleExpanded()
        }
    }

    component MetricRow: RowLayout {
        property string label: ""
        property string valueText: _t.emptyValue
        property color  valueColor: _root._valueColor(valueText !== _t.emptyValue)
        property string iconType: ""
        property color  iconColor: _t.textSecondary
        property bool   alignRight: false

        Layout.alignment: alignRight ? Qt.AlignRight : Qt.AlignLeft
        spacing: _t.spacingUnit

        HudIcon {
            visible: iconType !== "" && !alignRight
            iconType: parent.iconType
            iconColor: parent.iconColor
        }
        ColumnLayout {
            spacing: 1
            Layout.alignment: alignRight ? Qt.AlignRight : Qt.AlignLeft
            // Take the remaining cell width and allow shrinking, so long (Georgian)
            // labels wrap inside the grid column instead of running out of the card.
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Text {
                Layout.fillWidth: true
                text: label
                color: _t.textSecondary
                font.pixelSize: _t.fontCaption
                font.family: _t.fontFamily
                font.weight: Font.Medium
                horizontalAlignment: alignRight ? Text.AlignRight : Text.AlignLeft
                wrapMode: Text.WordWrap
                maximumLineCount: 2
                elide: Text.ElideRight
            }
            Text {
                text: valueText
                color: valueColor
                font.pixelSize: _t.fontBody
                font.bold: true
                font.family: _t.fontFamilyNumeric
                horizontalAlignment: alignRight ? Text.AlignRight : Text.AlignLeft
                style: Text.Outline
                styleColor: _t.textOutline
            }
        }
        HudIcon {
            visible: iconType !== "" && alignRight
            iconType: parent.iconType
            iconColor: parent.iconColor
        }
    }

    // Shared label-column width so every GPS value lines up at the same x.
    // Sized to fit the *translated* labels (Georgian "განედი"/"გრძედი" are 6 glyphs,
    // wider than the Latin "Lat"/"Lon") so the value never overlaps the label.
    readonly property real _gpsLabelColWidth: ScreenTools.defaultFontPixelWidth * 8

    component GpsDataRow: RowLayout {
        id: gpsRow
        property string label: ""
        property string valueText: _t.emptyValue
        property color  valueColor: _t.telemetryAccent
        property bool   copyable: true
        property bool   _copied: false

        Layout.fillWidth: true
        spacing: _t.spacingUnit

        Text {
            text: label
            color: _t.textSecondary
            font.pixelSize: _t.fontCaption
            font.family: _t.fontFamily
            font.weight: Font.Medium
            Layout.preferredWidth: _root._gpsLabelColWidth
        }
        Text {
            text: gpsRow._copied ? qsTr("Copied") : valueText
            color: gpsRow._copied ? _t.safeOk : valueColor
            font.pixelSize: _t.fontBody
            font.bold: true
            font.family: _t.fontFamilyNumeric
            horizontalAlignment: Text.AlignLeft
            elide: Text.ElideRight
            style: Text.Outline
            styleColor: _t.textOutline
        }
        QGCColoredImage {
            visible:            copyable && !gpsRow._copied && valueText !== _t.emptyValue
            Layout.preferredWidth:  _t.fontMicro * 1.1
            Layout.preferredHeight: Layout.preferredWidth
            sourceSize.height:  Layout.preferredHeight
            source:             "/InstrumentValueIcons/edit-copy.svg"
            color:              _t.textSecondary
            opacity:            0.6
        }
        Item { Layout.fillWidth: true }   // absorb slack — keep label+value grouped left

        Timer {
            id: copyResetTimer
            interval: 1500
            onTriggered: gpsRow._copied = false
        }

        // Pointer handlers instead of an anchored MouseArea: a Layout must not position its
        // children through anchors (undefined behaviour, runtime warning).
        HoverHandler {
            enabled:     gpsRow.copyable && gpsRow.valueText !== _t.emptyValue
            cursorShape: Qt.PointingHandCursor
        }
        TapHandler {
            enabled: gpsRow.copyable && gpsRow.valueText !== _t.emptyValue
            onTapped: {
                QGroundControl.copyToClipboard(gpsRow.valueText)
                gpsRow._copied = true
                copyResetTimer.restart()
            }
        }
    }

    component HudSectionLabel: Text {
        property string title: ""

        text: title
        style: Text.Outline
        styleColor: _t.textOutline
        color: _t.textSecondary
        font.pixelSize: _t.fontMicro
        font.family: _t.fontFamily
        font.weight: Font.DemiBold
        font.letterSpacing: 0.4
        opacity: 0.92
        Layout.fillWidth: true
        horizontalAlignment: Text.AlignHCenter
        bottomPadding: _t.spacingUnit * 0.35
    }

    component CompassDial: Rectangle {
        id:             compassRoot
        property real  dialSize: _root._instrumentSize
        // Labels follow the dial size (not the global font scale) so N/E/S/W and the
        // Mag/True readout never collide when the dial shrinks on phones.
        readonly property real _labelPx: Math.max(_t.fontMicro, Math.min(_t.fontCaption, dialSize * 0.16))
        readonly property real _edge:    Math.max(3, dialSize * 0.08)

        // implicit + Layout sizing so the RowLayout gives the compass the SAME
        // diameter as the attitude wrapper (which is sized via Layout.preferredWidth).
        implicitWidth:          dialSize
        implicitHeight:         dialSize
        Layout.preferredWidth:  dialSize
        Layout.preferredHeight: dialSize
        width:          dialSize
        height:         dialSize
        radius:         width / 2
        color:          "transparent"
        border.width:   1.5
        border.color:   _t.instrumentBorder

        Repeater {
            model: 12
            Rectangle {
                width:  1.5
                height: (index % 3 === 0) ? 8 : 4
                color:  _t.textSecondary
                x:      compassRoot.width / 2 - width / 2
                y:      2
                transformOrigin: Item.Bottom
                transform: Rotation {
                    angle: index * 30
                    origin.x: width / 2
                    origin.y: compassRoot.height / 2 - 2
                }
            }
        }

        Text {
            text: "N"
            color: _t.textPrimary
            font.bold: true
            font.pixelSize: compassRoot._labelPx
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            anchors.topMargin: compassRoot._edge
        }
        Text {
            text: "S"
            color: _t.textPrimary
            font.bold: true
            font.pixelSize: compassRoot._labelPx
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: compassRoot._edge
        }
        Text {
            text: "W"
            color: _t.textPrimary
            font.bold: true
            font.pixelSize: compassRoot._labelPx
            anchors.verticalCenter: parent.verticalCenter
            anchors.left: parent.left
            anchors.leftMargin: compassRoot._edge
        }
        Text {
            text: "E"
            color: _t.textPrimary
            font.bold: true
            font.pixelSize: compassRoot._labelPx
            anchors.verticalCenter: parent.verticalCenter
            anchors.right: parent.right
            anchors.rightMargin: compassRoot._edge
        }

        Canvas {
            id:                 arrowCanvas
            anchors.centerIn:   parent
            width:              compassRoot.dialSize * 0.22
            height:             width
            rotation:           !isNaN(_root._magneticHeadingDeg())
                                ? _root._magneticHeadingDeg() : 0

            onPaint: {
                var ctx = getContext("2d")
                var cx = width / 2
                var cy = height / 2
                ctx.reset()
                ctx.fillStyle = _t.textPrimary
                ctx.beginPath()
                ctx.moveTo(cx, 2)
                ctx.lineTo(width - 2, height - 2)
                ctx.lineTo(cx, cy)
                ctx.lineTo(2, height - 2)
                ctx.closePath()
                ctx.fill()
                ctx.strokeStyle = _t.textOutline
                ctx.lineWidth = 1.5
                ctx.stroke()
            }

            Connections {
                target: _activeVehicle ? _activeVehicle.heading : null
                function onRawValueChanged() { arrowCanvas.requestPaint() }
            }
            Connections {
                target: _activeVehicle ? _activeVehicle.gps.lat : null
                function onRawValueChanged() { arrowCanvas.requestPaint() }
            }
            Connections {
                target: _activeVehicle ? _activeVehicle.gps.lon : null
                function onRawValueChanged() { arrowCanvas.requestPaint() }
            }

            Component.onCompleted: requestPaint()
        }

        Column {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom:           parent.bottom
            anchors.bottomMargin:       compassRoot.height * 0.10
            spacing:                    1

            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text:               qsTr("Mag") + " " + _root._magneticHeadingLabel()
                color:              _t.textPrimary
                font.bold:          true
                font.pixelSize:     compassRoot._labelPx
                font.family:        _t.fontFamilyNumeric
                style:              Text.Outline
                styleColor:         _t.textOutline
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text:               qsTr("True") + " " + _root._trueHeadingLabel()
                color:              _t.telemetryAccent
                font.bold:          true
                font.pixelSize:     compassRoot._labelPx
                font.family:        _t.fontFamilyNumeric
                style:              Text.Outline
                styleColor:         _t.textOutline
            }
        }
    }

    // Tap outside HUD to collapse expanded details. Passive: the press is handed on to
    // the map underneath, so a tap collapses the card AND still reaches the map.
    // Keyboard users cannot tap outside to dismiss the card; Escape does the same.
    Shortcut {
        sequence:   "Escape"
        enabled:    _hudExpanded || _hudEditMode
        onActivated: {
            _flyViewPrefs.flyHudExpanded = false
            _root._hudEditMode = false
        }
    }

    Shortcut {
        sequence:   "H"
        onActivated: _flyViewPrefs.flyHudExpanded = !_flyViewPrefs.flyHudExpanded
    }

    Shortcut {
        sequence:   "C"
        onActivated: _flyViewPrefs.flyCameraPanelExpanded = !_flyViewPrefs.flyCameraPanelExpanded
    }

    MouseArea {
        anchors.fill:               parent
        visible:                    _hudExpanded && osRoot.visible
        z:                          QGroundControl.zOrderWidgets + 1
        propagateComposedEvents:    true
        onPressed: (mouse) => {
            _flyViewPrefs.flyHudExpanded = false
            mouse.accepted = false
        }
    }

    // ---- Central HUD panel (screenshot reference layout) ----
    Item {
        id:                     osRoot
        anchors.bottom:         parent.bottom
        // Dock padding extends below osColumn — offset so the dock's outer edge sits
        // exactly dockBottomMargin above the bottom (same baseline as the PiP).
        anchors.bottomMargin:   dockBottomMargin + hudDock.dockPad
        // Centered, but pushed right of anything docked on the bottom-left (the video/map
        // PiP) so the two never overlap on narrow screens. Desktop: usually just centered.
        property real _leftClear: (parentToolInsets ? parentToolInsets.leftEdgeBottomInset : 0) + _margin * 0.5
        Behavior on _leftClear { NumberAnimation { duration: _t.motionPanel; easing.type: Easing.OutCubic } }

        // The two end widths do not depend on the animation, so the card content is laid
        // out once at its final width and never re-wraps while the panel moves.
        readonly property int  _cellCount:      _root._compactKeys.length
        readonly property real _rowWidth:       _cellCount * _metricCellWidth + Math.max(0, _cellCount - 1) * _metricColumnGap
        readonly property real _addSlotWidth:   _cellCount < 6 ? _metricColumnGap + Math.max(_t.spacingUnit * 4, _root._minTouchSize) : 0
        readonly property real _collapsedWidth: Math.min(_root.width - _margin * 2,
                                                         Math.max(_hudCompactWidth,
                                                                  _rowWidth + _t.spacingUnit * 9.5))
        readonly property real _openWidth:      Math.max(Math.min(_root.width - _margin * 3,
                                                                  ScreenTools.defaultFontPixelWidth * _t.hudExpandedMaxWidthEm),
                                                         Math.min(_root.width - _margin * 2,
                                                                  _rowWidth + _addSlotWidth + _t.spacingUnit * 3
                                                                  + hudEditButton.doneWidth * 2))
        x:                      Math.max(Math.min((_root.width - width) / 2, _root.width - width - _margin * 0.5),
                                         Math.min(_leftClear, Math.max(0, _root.width - width)))
        // Dock and expanded card share this width, so both edges line up.
        width:                  _root._lerp(_collapsedWidth, _openWidth, _root._openProgress)
        height:                 osColumn.implicitHeight
        // Show on mobile/touch too — otherwise the stock TelemetryValuesBar is
        // disabled in this fork and the operator gets no telemetry panel at all.
        visible:                true
        z:                      QGroundControl.zOrderWidgets + 2

        // One glass dock behind the instruments and the compact metric row, so the
        // HUD reads as a single unit instead of separate plates. osColumn sits at
        // (0,0) in osRoot, so its children's coordinates are usable directly.
        GlassBackdrop {
            id:             hudDock
            readonly property real dockPad:  _t.spacingUnit * 1.5
            x:              0
            // compactContainer.y without the dials, 0 with them
            readonly property real _topY: _t.spacingUnit * (1 - _root._instrumentReveal)
            y:              _topY - dockPad
            width:          osRoot.width
            height:         (compactContainer.y + compactContainer.height) - _topY + dockPad * 2
            z:              -1
            cornerRadius:   _t.radiusLg
            tint:           _t.glassTint
            fallbackTint:   _t.glassDockFallback

            function _publishCompactHeight() {
                // Only at rest: intermediate heights would resize the PiP during the animation
                if (_root._openProgress === 0 && _root._editProgress === 0 && height > 0) {
                    _root.hudCompactDockHeight = height
                }
            }
            Connections {
                target: _root
                function on_OpenProgressChanged() { hudDock._publishCompactHeight() }
                function on_EditProgressChanged() { hudDock._publishCompactHeight() }
            }
            onHeightChanged:        _publishCompactHeight()
            Component.onCompleted:  _publishCompactHeight()

            // Hairline between the instrument row and the metric strip
            Rectangle {
                x:          _t.radiusLg
                width:      parent.width - _t.radiusLg * 2
                height:     1
                y:          (instrumentRow.y + instrumentRow.height + compactContainer.y) / 2 - hudDock.y
                visible:    _root._instrumentReveal > 0
                opacity:    _root._instrumentReveal
                color:      _t.glassDivider
            }
        }

        // Edit / Done toggle — top-right corner of the dock, so it never pushes the
        // metric row off-centre or sticks out of the panel.
        Rectangle {
            id:                     hudEditButton
            Accessible.role:        Accessible.Button
            Accessible.name:        _root._hudEditMode ? qsTr("Done") : qsTr("Edit telemetry")
            Accessible.onPressAction: _root._hudEditMode = !_root._hudEditMode
            anchors.right:          hudDock.right
            anchors.top:            hudDock.top
            anchors.margins:        _t.spacingUnit
            z:                      1
            readonly property real doneWidth: editButtonText.implicitWidth + _t.spacingUnit * 2.5
            width:                  _hudEditMode ? doneWidth : height
            height:                 _t.spacingUnit * 3.25
            radius:                 height / 2
            color:                  _hudEditMode ? "#330A84FF"
                                                 : (editButtonMouse.containsMouse ? Qt.rgba(1, 1, 1, 0.10) : "transparent")
            border.width:           activeFocus ? 2 : (_hudEditMode ? 1 : 0)
            border.color:           activeFocus ? _t.telemetryAccent : "#800A84FF"
            activeFocusOnTab:       true
            Keys.onReturnPressed:   _root._hudEditMode = !_root._hudEditMode
            Keys.onSpacePressed:    _root._hudEditMode = !_root._hudEditMode
            Behavior on color { ColorAnimation { duration: 100 } }

            Text {
                id:                 editButtonText
                anchors.centerIn:   parent
                visible:            _hudEditMode
                text:               qsTr("Done")
                color:              _hudEditMode ? _t.telemetryAccent : _t.textSecondary
                opacity:            _hudEditMode || editButtonMouse.containsMouse ? 1.0 : 0.6
                font.family:        _t.fontFamily
                font.pixelSize:     _t.fontCaption
                font.weight:        _hudEditMode ? Font.DemiBold : Font.Normal
            }
            // Pencil as an SVG — "✎" is missing from the Android system fonts (rendered "▯").
            QGCColoredImage {
                anchors.centerIn:   parent
                visible:            !_hudEditMode
                width:              _t.fontCaption * 1.2
                height:             width
                sourceSize.height:  height
                source:             "/InstrumentValueIcons/edit-pencil.svg"
                color:              _t.textSecondary
                opacity:            1.0
            }
            MouseArea {
                id:             editButtonMouse
                anchors.centerIn: parent
                width:          Math.max(parent.width, _root._minTouchSize)
                height:         Math.max(parent.height, _root._minTouchSize)
                hoverEnabled:   true
                cursorShape:    Qt.PointingHandCursor
                onClicked:      _root._hudEditMode = !_root._hudEditMode
            }
        }

        ColumnLayout {
            id:                 osColumn
            width:              parent.width
            // Gaps live in the item margins: a fixed spacing made the panel jump by one
            // unit in the last frame, when the collapsed card left the layout.
            spacing:            0

            RowLayout {
                id:                     instrumentRow
                Layout.alignment:       Qt.AlignHCenter
                Layout.preferredHeight: _instrumentSize * _root._instrumentReveal
                Layout.maximumHeight:   Layout.preferredHeight
                visible:                _root._instrumentReveal > 0
                opacity:                _root._instrumentReveal
                scale:                  _root._instrumentReveal
                spacing:                _t.spacingUnit * 2

                Item {
                    // Same outer diameter + glass ring as CompassDial so the two
                    // instruments read as a matched pair.
                    Layout.preferredWidth:  _instrumentSize
                    Layout.preferredHeight: _instrumentSize
                    Layout.alignment:       Qt.AlignVCenter

                    Rectangle {
                        anchors.fill:       parent
                        radius:             width / 2
                        color:              "transparent"
                        border.width:       1.5
                        border.color:       _t.instrumentBorder
                    }
                    QGCAttitudeWidget {
                        anchors.centerIn:   parent
                        size:               _instrumentSize - 4   // inset so the glass ring shows (matches compass)
                        vehicle:            _activeVehicle
                        showHeading:        false
                        opacity:            _hasVehicle ? 1.0 : 0.75
                    }
                }

                CompassDial {
                    Layout.alignment: Qt.AlignVCenter
                }
            }

            Item {
                id:                 compactContainer
                Layout.alignment:   Qt.AlignHCenter
                // Clear the compass Mag/True readout above
                Layout.topMargin:   _t.spacingUnit * (1 + _root._instrumentReveal)
                implicitWidth:      compactRow.implicitWidth
                implicitHeight:     compactRow.implicitHeight

                // Operator-configurable telemetry cells (centered).
                RowLayout {
                    id:                 compactRow
                    anchors.centerIn:   parent
                    spacing:            _metricColumnGap

                    Repeater {
                        model: _compactKeys
                        delegate: Item {
                            id:                     cell
                            property string _key:   modelData
                            property int    _idx:   index
                            Layout.preferredWidth:  _metricCellWidth
                            Layout.alignment:       Qt.AlignVCenter
                            implicitWidth:          _metricCellWidth
                            implicitHeight:         _root._lerp(viewMetric.implicitHeight, editCol.implicitHeight, _root._editProgress)

                            // Hairline between cells — the row reads as one strip of the dock.
                            Rectangle {
                                visible:                cell._idx > 0 && !_hudEditMode
                                x:                      -_metricColumnGap / 2
                                anchors.verticalCenter: parent.verticalCenter
                                width:                  1
                                height:                 parent.height * 0.6
                                color:                  _t.glassDivider
                            }

                            FloatingMetric {
                                id:             viewMetric
                                width:          parent.width
                                visible:        !_hudEditMode
                                togglesExpand:  true
                                plate:          false
                                label:          _root._metricLabel(cell._key)
                                valueText:      _root._metricValue(cell._key)
                                valueColor:     _root._metricColor(cell._key)
                                alert:          _root._metricColor(cell._key) == _t.safeCrit
                            }

                            ColumnLayout {
                                id:         editCol
                                width:      parent.width
                                visible:    _hudEditMode
                                opacity:    _root._editProgress
                                spacing:    _t.spacingUnit * 0.4

                                HudComboBox {
                                    Layout.fillWidth:   true
                                    model:              _root._catalogLabels
                                    currentIndex:       _root._catalogIndexOf(cell._key)
                                    onActivated:        _root._setCompactKey(cell._idx, _root._metricCatalog[currentIndex].key)
                                }
                                RowLayout {
                                    Layout.alignment:   Qt.AlignHCenter
                                    visible:            _root._compactKeys.length > 1
                                    spacing:            _t.spacingUnit * 0.4
                                    Layout.minimumHeight: _root._minTouchSize
                                    Layout.minimumWidth:  _root._minTouchSize * 2
                                    QGCColoredImage {
                                        Layout.preferredWidth:  _t.fontMicro
                                        Layout.preferredHeight: _t.fontMicro
                                        sourceSize.height:      height
                                        source:                 "/res/XDelete.svg"
                                        color:                  _t.safeCrit
                                    }
                                    Text {
                                        text:               qsTr("remove")
                                        color:              _t.safeCrit
                                        font.family:        _t.fontFamily
                                        font.pixelSize:     _t.fontMicro
                                    }
                                    Accessible.role:        Accessible.Button
                                    Accessible.name:        qsTr("remove")
                                    Accessible.onPressAction: _root._removeCompactSlot(cell._idx)
                                    TapHandler { onTapped: _root._removeCompactSlot(cell._idx) }
                                }
                            }
                        }
                    }

                    // Add a metric slot (edit mode only)
                    Rectangle {
                        visible:                _hudEditMode && _root._compactKeys.length < 6
                        Layout.alignment:       Qt.AlignVCenter
                        Layout.preferredWidth:  Math.max(_t.spacingUnit * 4, _root._minTouchSize)
                        Layout.preferredHeight: Math.max(_t.spacingUnit * 4, _root._minTouchSize)
                        radius:                 width / 2
                        color:                  Qt.rgba(1, 1, 1, 0.06)
                        border.width:           activeFocus ? 2 : 1
                        border.color:           activeFocus ? _t.telemetryAccent : _t.glassEdge
                        activeFocusOnTab:       true
                        Keys.onReturnPressed:   _root._addCompactSlot()
                        Keys.onSpacePressed:    _root._addCompactSlot()
                        Accessible.role:        Accessible.Button
                        Accessible.name:        qsTr("add metric")
                        Accessible.onPressAction: _root._addCompactSlot()
                        Text { anchors.centerIn: parent; text: "+"; color: _t.textSecondary; font.pixelSize: _t.fontBody }
                        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: _root._addCompactSlot() }
                    }
                }

            }

            Rectangle {
                id:                     expandedCard
                clip:                   true
                // Also shown while editing so the expanded-metric pickers are
                // reachable from the (collapsed-position) pencil button.
                property real _targetHeight: Math.min(expandedBody.implicitHeight + _t.spacingUnit * 2, _root._maxCardHeight)
                // Rows that appear while the card is open (GPS lock, mission) still slide in
                Behavior on _targetHeight {
                    enabled: _root._openProgress === 1
                    NumberAnimation { duration: _t.motionPanel; easing.type: Easing.OutCubic }
                }
                readonly property real _animatedHeight: _targetHeight * _root._openProgress

                visible:                _root._openProgress > 0
                opacity:                Math.min(1, _root._openProgress * 2)

                Layout.fillWidth:       true
                Layout.topMargin:       _t.spacingUnit * 2.5 * _root._openProgress
                radius:                 _t.radiusLg
                color:                  "transparent"
                // Capped so the card never runs off a short (phone) screen; the content
                // scrolls inside expandedFlick instead.
                implicitHeight:         _animatedHeight
                Layout.preferredHeight: _animatedHeight
                Layout.maximumHeight:   _animatedHeight

                GlassBackdrop {
                    anchors.fill:   parent
                    cornerRadius:   _t.radiusLg
                    tint:           _t.glassTintStrong
                    fallbackTint:   _t.hudGlassStrong
                    z:              -1
                }

                Flickable {
                    id:                 expandedFlick
                    // Final size from the first frame; the card only uncovers it
                    anchors.top:                parent.top
                    anchors.topMargin:          _t.spacingUnit
                    anchors.horizontalCenter:   parent.horizontalCenter
                    width:              osRoot._openWidth - _t.spacingUnit * 2
                    height:             expandedCard._targetHeight - _t.spacingUnit * 2
                    contentWidth:       width
                    contentHeight:      expandedBody.implicitHeight
                    interactive:        contentHeight > height
                    boundsBehavior:     Flickable.StopAtBounds
                    clip:               true
                    ScrollBar.vertical: ScrollBar { policy: expandedFlick.interactive ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff }

                ColumnLayout {
                    id:                 expandedBody
                    width:              expandedFlick.width
                    spacing:            _t.spacingUnit

                    RowLayout {
                        Layout.alignment:   Qt.AlignHCenter
                        spacing:            _t.spacingUnit * 2
                        visible:            _root._missionNavVisible()

                        FloatingMetric {
                            Layout.preferredWidth:  _metricCellWidth
                            label:                  qsTr("WP Distance")
                            valueText:              _root._factWithUnit(
                                _activeVehicle ? _activeVehicle.distanceToNextWP : null, " m")
                        }
                        FloatingMetric {
                            Layout.preferredWidth:  _metricCellWidth
                            label:                  qsTr("WP Heading")
                            valueText:              _root._headingLabel(
                                _activeVehicle ? _activeVehicle.headingToNextWP : null)
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth:   true
                        spacing:            _t.spacingUnit * 0.4
                        visible:            _root._gpsPositionVisible()

                        GpsDataRow {
                            visible:    _root._mgrsText() !== _t.emptyValue
                            label:      qsTr("MGRS")
                            valueText:  _root._mgrsText()
                        }
                        RowLayout {
                            id: latLonRow
                            Layout.fillWidth: true
                            spacing:        _t.spacingUnit
                            property bool   _copied: false

                            Timer {
                                id: latLonCopyTimer
                                interval: 1500
                                onTriggered: latLonRow._copied = false
                            }

                            // Lat group (left half) — label column + value grouped together.
                            RowLayout {
                                Layout.fillWidth:       true
                                Layout.preferredWidth:  1
                                spacing:                _t.spacingUnit
                                Text {
                                    text: qsTr("Lat")
                                    color: _t.textSecondary
                                    font.pixelSize: _t.fontCaption
                                    font.family: _t.fontFamily
                                    font.weight: Font.Medium
                                    Layout.preferredWidth: _root._gpsLabelColWidth
                                }
                                Text {
                                    text: latLonRow._copied ? qsTr("Copied") : _root._coordText(
                                        _activeVehicle ? _activeVehicle.gps.lat : null, 5)
                                    color: latLonRow._copied ? _t.safeOk : _t.telemetryAccent
                                    font.pixelSize: _t.fontBody
                                    font.bold: true
                                    font.family: _t.fontFamilyNumeric
                                    horizontalAlignment: Text.AlignLeft
                                    style: Text.Outline
                                    styleColor: _t.textOutline
                                }
                                Item { Layout.fillWidth: true }
                            }

                            // Lon group (right half).
                            RowLayout {
                                Layout.fillWidth:       true
                                Layout.preferredWidth:  1
                                spacing:                _t.spacingUnit
                                Text {
                                    text: qsTr("Lon")
                                    color: _t.textSecondary
                                    font.pixelSize: _t.fontCaption
                                    font.family: _t.fontFamily
                                    font.weight: Font.Medium
                                    Layout.preferredWidth: _root._gpsLabelColWidth
                                }
                                Text {
                                    text: latLonRow._copied ? "" : _root._coordText(
                                        _activeVehicle ? _activeVehicle.gps.lon : null, 5)
                                    color: latLonRow._copied ? _t.safeOk : _t.telemetryAccent
                                    font.pixelSize: _t.fontBody
                                    font.bold: true
                                    font.family: _t.fontFamilyNumeric
                                    horizontalAlignment: Text.AlignLeft
                                    style: Text.Outline
                                    styleColor: _t.textOutline
                                }
                                QGCColoredImage {
                                    visible:            !latLonRow._copied && _activeVehicle && _activeVehicle.gps.lat.value !== 0
                                    Layout.preferredWidth:  _t.fontMicro * 1.1
                                    Layout.preferredHeight: Layout.preferredWidth
                                    sourceSize.height:  Layout.preferredHeight
                                    source:             "/InstrumentValueIcons/edit-copy.svg"
                                    color:              _t.textSecondary
                                    opacity:            0.6
                                }
                                Item { Layout.fillWidth: true }
                            }

                            HoverHandler {
                                enabled:     _activeVehicle && _activeVehicle.gps.lat.rawValue !== undefined && _activeVehicle.gps.lat.value !== 0
                                cursorShape: Qt.PointingHandCursor
                            }
                            TapHandler {
                                enabled: _activeVehicle && _activeVehicle.gps.lat.rawValue !== undefined && _activeVehicle.gps.lat.value !== 0
                                onTapped: {
                                    if (_activeVehicle && _activeVehicle.gps.lat.rawValue !== undefined && _activeVehicle.gps.lon.rawValue !== undefined) {
                                        var latStr = _activeVehicle.gps.lat.rawValue.toFixed(6)
                                        var lonStr = _activeVehicle.gps.lon.rawValue.toFixed(6)
                                        QGroundControl.copyToClipboard(latStr + ", " + lonStr)
                                        latLonRow._copied = true
                                        latLonCopyTimer.restart()
                                    }
                                }
                            }
                        }
                        GpsDataRow {
                            label:      qsTr("HDOP")
                            valueText:  _root._hdopText()
                            valueColor: _root._gpsColor()
                            copyable:   false
                        }
                    }

                    HudSectionLabel { title: qsTr("Telemetry") }

                    // Configurable telemetry grid — display (2 columns).
                    GridLayout {
                        Layout.fillWidth:   true
                        visible:            !_hudEditMode
                        columns:            2
                        columnSpacing:      _t.spacingUnit * 2
                        rowSpacing:         _t.spacingUnit * 0.55

                        Repeater {
                            model: _expandedKeys
                            delegate: MetricRow {
                                Layout.fillWidth:   true
                                label:      _root._metricLabel(modelData)
                                valueText:  _root._metricValue(modelData)
                                valueColor: _root._metricColor(modelData)
                                iconType:   _root._metricIcon(modelData)
                            }
                        }
                    }

                    // Configurable telemetry grid — editor (pickers).
                    GridLayout {
                        Layout.fillWidth:   true
                        visible:            _hudEditMode
                        columns:            2
                        columnSpacing:      _t.spacingUnit * 2
                        rowSpacing:         _t.spacingUnit * 0.5

                        Repeater {
                            model: _expandedKeys
                            delegate: RowLayout {
                                id:               expandedSlot
                                // Slot position in _expandedKeys. Must be captured here:
                                // inside onActivated `index` is ComboBox.activated's argument
                                // (catalog index), which shadows the Repeater index.
                                readonly property int slotIndex: index
                                Layout.fillWidth: true
                                spacing:          _t.spacingUnit * 0.5
                                HudComboBox {
                                    Layout.fillWidth:   true
                                    model:              _root._catalogLabels
                                    currentIndex:       _root._catalogIndexOf(modelData)
                                    onActivated: (catalogIndex) => _root._setExpandedKey(
                                        expandedSlot.slotIndex, _root._metricCatalog[catalogIndex].key)
                                }
                                Item {
                                    visible:                _root._expandedKeys.length > 1
                                    Layout.preferredWidth:  _root._minTouchSize
                                    Layout.preferredHeight: _root._minTouchSize
                                    Layout.alignment:       Qt.AlignVCenter
                                    Accessible.role:        Accessible.Button
                                    Accessible.name:        qsTr("remove")
                                    Accessible.onPressAction: _root._removeExpandedSlot(expandedSlot.slotIndex)
                                    QGCColoredImage {
                                        anchors.centerIn:   parent
                                        width:              _t.fontBody
                                        height:             _t.fontBody
                                        sourceSize.height:  height
                                        source:             "/res/XDelete.svg"
                                        color:              _t.safeCrit
                                    }
                                    MouseArea {
                                        anchors.fill:       parent
                                        cursorShape:        Qt.PointingHandCursor
                                        onClicked:          _root._removeExpandedSlot(expandedSlot.slotIndex)
                                    }
                                }
                            }
                        }
                    }

                    // Add an expanded metric (edit mode).
                    Rectangle {
                        visible:                _hudEditMode && _root._expandedKeys.length < 12
                        Layout.alignment:       Qt.AlignHCenter
                        Layout.topMargin:       _t.spacingUnit * 0.3
                        // Sized to the (longer) Georgian label; touch-height on every screen.
                        Layout.preferredWidth:  addExpandedText.implicitWidth + _t.spacingUnit * 3
                        Layout.preferredHeight: Math.max(_t.spacingUnit * 3.5, _root._minTouchSize)
                        radius:                 _t.radiusSm
                        color:                  _t.hudMetricPlate
                        border.width:           activeFocus ? 2 : 1
                        border.color:           activeFocus ? _t.telemetryAccent : _t.hudBorder
                        activeFocusOnTab:       true
                        Keys.onReturnPressed:   _root._addExpandedSlot()
                        Keys.onSpacePressed:    _root._addExpandedSlot()
                        Text {
                            id:                 addExpandedText
                            anchors.centerIn:   parent
                            text:               qsTr("+ add metric")
                            color:              _t.textPrimary
                            font.family:        _t.fontFamily
                            font.pixelSize:     _t.fontMicro
                        }
                        Accessible.role:        Accessible.Button
                        Accessible.name:        qsTr("add metric")
                        Accessible.onPressAction: _root._addExpandedSlot()
                        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: _root._addExpandedSlot() }
                    }
                }
                }   // Flickable
            }
        }
    }

    // Legacy id for tool insets
    property alias hudPanel: osRoot


    QGCToolInsets {
        id:                     _toolInsets
        leftEdgeTopInset:       parentToolInsets ? parentToolInsets.leftEdgeTopInset : 0
        leftEdgeCenterInset:    parentToolInsets ? parentToolInsets.leftEdgeCenterInset : 0
        leftEdgeBottomInset:    parentToolInsets ? parentToolInsets.leftEdgeBottomInset : 0
        rightEdgeTopInset:      parentToolInsets ? parentToolInsets.rightEdgeTopInset : 0
        rightEdgeCenterInset:   parentToolInsets ? parentToolInsets.rightEdgeCenterInset : 0
        rightEdgeBottomInset:   parentToolInsets ? parentToolInsets.rightEdgeBottomInset : 0
        topEdgeLeftInset:       parentToolInsets ? parentToolInsets.topEdgeLeftInset : 0
        topEdgeCenterInset:     parentToolInsets ? parentToolInsets.topEdgeCenterInset : 0
        topEdgeRightInset:      parentToolInsets ? parentToolInsets.topEdgeRightInset : 0
        bottomEdgeLeftInset:    parentToolInsets ? parentToolInsets.bottomEdgeLeftInset : 0
        bottomEdgeCenterInset:  osRoot.visible
                                    ? osRoot.height + (_bottomSafe * 2)
                                    : (parentToolInsets ? parentToolInsets.bottomEdgeCenterInset : 0)
        bottomEdgeRightInset:   parentToolInsets ? parentToolInsets.bottomEdgeRightInset : 0
    }
}
