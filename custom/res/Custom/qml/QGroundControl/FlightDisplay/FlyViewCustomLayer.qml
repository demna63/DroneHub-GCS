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
import QtQuick.Shapes
import QtCore

import QGroundControl
import QGroundControl.Controls
import QGroundControl.FlyView
import QGroundControl.FlightMap
import QGroundControl.Viewer3D

Item {
    id: _root

    property var parentToolInsets
    property var totalToolInsets:   _toolInsets
    property var mapControl

    /// Distance from the layer's bottom edge to the bottom of the instrument cluster. FlyView sets
    /// it to the PiP margin so the dock and the collapsed video/map PiP share a baseline.
    property real dockBottomMargin: _bottomSafe
    /// Small cluster in a narrow strip (Application Settings are open next to it)
    property bool compact: false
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
        property string clusterMetricKeys:  "battery,groundSpeed,altitude,distanceToHome"
        property string expandedMetricKeys: "distanceToHome,amsl,climbRate,airSpeed,flightTime,voltage,current,timeRemaining,temperature,wind"
    }

    property bool _hudEditMode: false

    /// Phones / short landscape windows: the desktop-sized HUD (fixed 100–128 px dials,
    /// 28 px values) took half the screen height on a phone. Scale the whole HUD by the
    /// available height; desktop windows taller than 640 px stay at 1.0 (unchanged).
    /// Test on desktop with `--fake-mobile` and a ~900×410 window.
    readonly property bool _compactUi:  ScreenTools.isMobile || ScreenTools.isFakeMobile || compact || height < 560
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
    /// For the widget layer: height the collapsed HUD takes at the bottom, and its width.
    /// Neither depends on the right-edge insets, so the engineer panel can read them.
    readonly property real hudFootprint:        _dockReservedHeight + dockBottomMargin
    readonly property real hudCollapsedWidth:   osRoot._collapsedWidth
    readonly property real _dockReservedHeight: clusterBox.slabHeight + _t.spacingUnit * 3
                                                + (_hideInstruments ? 0 : Math.max(0, _c.lens * 2 - clusterBox.slabHeight))

    // Inline tokens — FlyViewCustomLayer compiles into FlightDisplayModule (qmlcache);
    // must not import Custom module (loads before engine import paths are ready).
    readonly property QtObject _t: QtObject {
        readonly property color brandPrimary:       "#0F7F79"
        readonly property color telemetryAccent:    "#58D8CE"   // targets, selection, focus — never a measured value
        readonly property color hudGlassStrong:     "#D9151820"   // telemetry card over map — readable scrim
        readonly property color hudMetricPlate:     "#C8151820"   // compact HUD metric cells over map
        readonly property color hudBorder:          "#55FFFFFF"
        // Frosted glass. Satellite tiles are dark enough for a light tint; street maps are
        // near-white, so the tint closes there to keep secondary text at ≥ 4.5:1.
        readonly property bool  darkMap:            !mapControl || mapControl.isSatelliteMap !== false
        readonly property color glassTintTop:       darkMap ? "#380E1416" : "#A80E1416"
        readonly property color glassTintBottom:    darkMap ? "#780B1012" : "#C80B1012"
        readonly property color glassTint:          darkMap ? "#700E1416" : "#B80E1416"   // small plates
        readonly property color glassTintStrong:    darkMap ? "#8C0C1113" : "#CC0C1113"   // expanded telemetry card
        readonly property real  glassDim:           darkMap ? -0.20 : -0.10
        readonly property color glassEdge:          "#40FFFFFF"   // hairline highlight edge
        readonly property color toastFill:          "#F0121A1C"   // plate with text over anything, as in Theme.qml
        readonly property color glassSheen:         "#1FFFFFFF"   // top reflection
        readonly property color glassButton:        "#A60E1416"
        readonly property color glassButtonHover:   "#CC1B2427"
        readonly property color tickMinor:          "#8CFFFFFF"
        readonly property color ballSky:            "#3DC4DCE6"
        readonly property color ballGround:         "#6E17120D"
        readonly property real  glassBlurPad:       24            // px sampled outside the plate (no dark blur edges)
        readonly property color glassDockFallback:  "#B3151820"   // dock over video / no live blur
        /// Without a link every number is the last known one: quiet, never in the colour of a live reading
        readonly property color textPrimary:        _root._linkLost ? textDisabled : "#FFFFFF"
        readonly property color textSecondary:      "#E0E6E8"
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
        // Metric plates of the expanded card — mirror Custom/Theme.qml (qmlcache cannot import Custom).
        readonly property real  hudMetricCellWidthEm:       12.5
        readonly property real  hudExpandedMaxWidthEm:      58
        readonly property string fontFamily:        "Noto Sans Georgian"
        readonly property string fontFamilyNumeric: "Barlow"
        // Floors keep labels legible on phones (12 px ≈ 7.9 px before the clamp).
        readonly property real  fontBody:           Math.max(17, 17 * _root._fontScale)
        readonly property real  fontCaption:        Math.max(13, 13 * _root._fontScale)
        readonly property real  fontMicro:          Math.max(13, 13 * _root._fontScale)
        readonly property string emptyValue:        "—"
    }

    // Cluster metrics (px): the desktop instrument and its phone version.
    readonly property QtObject _c: QtObject {
        readonly property bool full:        !_root._compactUi
        readonly property bool details:     full        // detail line and battery bar
        readonly property real lens:        full ? 112 : 66
        readonly property real ball:        full ? 69 : 36
        readonly property real slab:        full ? 106 : 62
        readonly property real corner:      full ? 30 : 22
        readonly property real shoulder:    full ? 22 : 15
        readonly property real pad:         full ? 28 : 20
        readonly property real gap:         full ? 14 : 10
        readonly property real cell:        full ? 104 : 86
        readonly property real label:       full ? 13 : 12
        readonly property real hero:        full ? 40 : 25
        readonly property real value:       full ? 32 : 23
        readonly property real unit:        full ? 14 : 12
        readonly property real detail:      14
        // Ring of flight functions
        readonly property real fanOuter:    full ? 306 : 248
        readonly property real fanRing:     full ? 242 : 198    // circle through the buttons
        readonly property real fanButton:   full ? 48 : 44
        readonly property real fanCell:     full ? 78 : 62
        // Baselines and bar position, measured from the slab's top
        readonly property real labelLine:   full ? 25 : 20
        readonly property real valueLine:   full ? 63 : 46
        readonly property real barLine:     69
        readonly property real detailLine:  90
    }

    property var  _activeVehicle:   QGroundControl.multiVehicleManager.activeVehicle
    readonly property bool _linkLost: !!_activeVehicle && _activeVehicle.vehicleLinkManager.communicationLost
    /// The time of the last data, while the link is lost
    property string _lostSince: ""
    function _noteLink() { _lostSince = _linkLost ? Qt.formatTime(new Date(), "HH:mm:ss") : "" }
    on_LinkLostChanged: _noteLink()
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

    function _factValue(fact) {
        if (!fact || fact.rawValue === undefined) {
            return _t.emptyValue
        }
        return fact.valueString
    }

    /// The value is in the units of the settings, so the unit must come from the fact too
    function _factWithUnit(fact) {
        var value = _factValue(fact)
        return value === _t.emptyValue ? value : value + " " + fact.units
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
            return _factWithUnit(_activeVehicle.wind.speed)
        }
        if (spd === _t.emptyValue) {
            return dir + "°"
        }
        return dir + "° · " + _factWithUnit(_activeVehicle.wind.speed)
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
        if (_hasVehicle && !_linkLost && _battery && _battery.voltage.rawValue < 0.5) {
            return _t.safeCrit      // no pack connected; NaN (unknown voltage) compares false
        }
        if (!_hasVehicle || _linkLost || isNaN(pct)) {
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
            return _t.textPrimary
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
        return _t.textPrimary
    }

    // ---- Flight functions around the lens ----
    // The commands are GuidedActionsController's own: this only chooses one. Every command still
    // waits for the slide to confirm. "Go to" and "Orbit" take a point on the map first
    // (globals.mapPickAction, see FlyViewMap-pick-point.patch).
    readonly property var  _guided:             globals.guidedControllerFlyView
    readonly property bool _functionsAvailable: _hasVehicle && !compact && !_hudEditMode && !!_guided
    readonly property bool _mapIsMain:          !!mapControl && !!mapControl.pipState
                                                && mapControl.pipState.state === mapControl.pipState.fullState
                                                && QGCViewer3DManager.displayMode !== QGCViewer3DManager.View3D
    readonly property bool _picking:            globals.mapPickAction !== 0
    readonly property bool _pickValid:          !_picking || (visible && _functionsAvailable && _mapIsMain && !_guided.guidedUIVisible
                                                              && (globals.mapPickAction === _guided.actionOrbit ? _guided.showOrbit : _guided.showGotoLocation))
    property bool _functionsOpen:       false
    /// Command that was chosen here and waits for its confirmation
    property int  _requestedAction:     -1
    property real _functionsProgress:   _functionsOpen ? 1 : 0
    Behavior on _functionsProgress { NumberAnimation { duration: _t.motionPanel; easing.type: Easing.OutCubic } }

    // Every function has one place, on the ground and in the air: what is not possible right now is dimmed, not
    // removed. Arm and Disarm share theirs, only one of them is possible at a time.
    readonly property var _functionKeys: {
        const keys = [_guided && _guided._vehicleArmed ? "disarm" : "arm", "takeoff", "mission", "pause", "return", "land", "goto", "orbit", "altitude", "speed"]
        if (_guided && _guided._useChecklist) {
            keys.push("checklist")
        }
        return keys
    }
    readonly property real _functionStep:   Math.min(30, 158 / (_functionKeys.length - 1)) * Math.PI / 180
    /// Neighbours touch, they never overlap: a tap has one meaning
    readonly property real _functionCell:   Math.min(_c.fanCell, 2 * _c.fanRing * Math.sin(_functionStep / 2))

    // 24 x 24 line icons
    readonly property var _functionIcons: ({
        "return":       "M4 11L12 4.5L20 11M6.5 9.5V19.5H17.5V9.5M10 19.5V14H14V19.5",
        "land":         "M12 4V15M7.5 10.5L12 15L16.5 10.5M5 20H19",
        "arm":          "M12 3.5V11.5M7.8 6.3A7.5 7.5 0 1 0 16.2 6.3",
        "disarm":       "M12 3.5V11.5M7.8 6.3A7.5 7.5 0 1 0 16.2 6.3M4 4L20 20",
        "takeoff":      "M12 16V5M7.5 9.5L12 5L16.5 9.5M5 20H19",
        "pause":        "M8.5 5.5V18.5M15.5 5.5V18.5",
        "mission":      "M8.5 18H15A3.25 3.25 0 0 0 15 11.5H9A3.25 3.25 0 0 1 9 5H15.5M4.5 18A2 2 0 1 0 8.5 18A2 2 0 1 0 4.5 18M15.5 5A2 2 0 1 0 19.5 5A2 2 0 1 0 15.5 5",
        "goto":         "M12 20.5C12 20.5 18 15 18 10A6 6 0 0 0 6 10C6 15 12 20.5 12 20.5ZM9.8 10A2.2 2.2 0 1 0 14.2 10A2.2 2.2 0 1 0 9.8 10",
        "orbit":        "M19 8.5A8 8 0 1 0 20 12M19.5 4.5V8.7H15.3M11 12A1 1 0 1 0 13 12A1 1 0 1 0 11 12",
        "altitude":     "M12 4V20M8 8L12 4L16 8M8 16L12 20L16 16",
        "speed":        "M5.6 18A8.5 8.5 0 1 1 18.4 18M12 13L16 9",
        "checklist":    "M5 12.5L10 17.5L19 7"
    })

    /// { label, icon, name (full name, for screen readers), action, enabled, pick }
    function _functionState(key) {
        const g = _guided
        const none = { label: "", icon: "", name: "", action: -1, enabled: false, pick: false }
        if (!g) {
            return none
        }
        const entry = (label, name, action, enabled, icon, pick) =>
            ({ label: label, icon: icon || key, name: name, action: action, enabled: !!enabled, pick: !!pick })
        switch (key) {
        case "arm":         return entry(qsTr("Arm"), g.armTitle, g.actionArm, g.showArm)
        case "disarm":      return entry(qsTr("Disarm"), g.disarmTitle, g.actionDisarm, g.showDisarm)
        case "takeoff":     return entry(qsTr("Takeoff"), g.takeoffTitle, g.actionTakeoff, g.showTakeoff)
        case "return":      return entry(qsTr("Return"), g.rtlTitle, g.actionRTL, g.showRTL)
        case "land":        return g.showLandAbort ? entry(qsTr("Go around"), g.landAbortTitle, g.actionLandAbort, true, "takeoff")
                                                   : entry(qsTr("Land"), g.landTitle, g.actionLand, g.showLand)
        case "pause":       return entry(qsTr("Pause"), g.pauseTitle, g.actionPause, g.showPause)
        case "mission":     return g._vehicleFlying ? entry(qsTr("Mission"), g.missionInFlightTitle, g.actionContinueMission, g.showContinueMission)
                                                    : entry(qsTr("Mission"), g.startMissionTitle, g.actionStartMission, g.showStartMission)
        case "goto":        return entry(qsTr("Go to"), g.gotoTitle, g.actionGoto, g.showGotoLocation && _mapIsMain, "", true)
        case "orbit":       return entry(qsTr("Orbit"), g.orbitTitle, g.actionOrbit, g.showOrbit && _mapIsMain, "", true)
        case "altitude":    return entry(qsTr("Altitude"), g.changeAltTitle, g.actionChangeAlt, g.showChangeAlt)
        case "speed":       return entry(qsTr("Speed"), g.changeSpeedTitle, g.actionChangeSpeed, g.showChangeSpeed)
        case "checklist":   return entry(qsTr("Checklist"), qsTr("Checklist"), -1, _activeVehicle && !_activeVehicle.armed)
        default:            return none
        }
    }

    /// Why a dimmed function is not possible right now; empty when it is
    function _functionReason(key) {
        const g = _guided
        if (!g || !_activeVehicle || _functionState(key).enabled) {
            return ""
        }
        const inAir = g._vehicleFlying
        switch (key) {
        case "arm":
        case "takeoff":
            return inAir ? qsTr("The vehicle is already flying") : qsTr("The vehicle or the checklist does not allow it yet, see the status menu")
        case "disarm":
            return qsTr("Not while flying")
        case "checklist":
            return qsTr("Only before the motors start")
        case "mission":
            return !g._missionAvailable ? qsTr("There is no mission in the vehicle")
                 : g._missionActive ? qsTr("The mission or the return is already running")
                 : inAir ? qsTr("The mission is finished") : qsTr("The vehicle or the checklist does not allow it yet, see the status menu")
        case "orbit":
            if (!_activeVehicle.supports.orbitMode) {
                return _activeVehicle.apmFirmware && _activeVehicle.multiRotor
                        ? qsTr("ArduPilot has no orbit command. Its Circle flight mode flies a circle") : qsTr("This vehicle has no orbit command")
            }
            break
        }
        if (!inAir) {
            return qsTr("Only in flight")
        }
        if ((key === "goto" || key === "orbit") && !_mapIsMain) {
            return qsTr("Needs the map in the main view")
        }
        if (g._missionActive && ["orbit", "altitude", "speed"].includes(key)) {
            return qsTr("Pause the mission first")
        }
        return key === "return" || key === "land" || key === "pause" ? qsTr("Already on") : qsTr("Not available for this vehicle right now")
    }
    /// The dimmed function that the pointer is on or that was tapped
    property string _askedFunction: ""
    Timer { id: askedTimer; interval: 5000; onTriggered: _root._askedFunction = "" }

    function _setFunctionsOpen(open) {
        _askedFunction = ""
        if (open && !_functionsAvailable) {
            return
        }
        if (open) {
            globals.mapPickAction = 0
            _flyViewPrefs.flyHudExpanded = false    // the card folds the lens away on a phone
        }
        _requestedAction = -1
        _functionsOpen = open
    }

    function _runFunction(key) {
        const f = _functionState(key)
        if (!f.enabled) {
            return
        }
        if (key === "checklist") {
            _setFunctionsOpen(false)
            mainWindow.preFlightChecklistRequest()
        } else if (f.pick) {
            _guided.confirmDialog.confirmCancelled()
            _setFunctionsOpen(false)
            globals.mapPickAction = f.action
        } else {
            _guided.confirmAction(f.action)
            _requestedAction = f.action     // after confirmAction(): it first cancels the pending one
            requestedTimer.restart()
        }
    }

    function _confirmationGone() {
        if (_guided && !_guided.guidedUIVisible && !requestedTimer.running && _requestedAction !== -1) {
            _setFunctionsOpen(false)
        }
    }

    on_FunctionsAvailableChanged:   if (!_functionsAvailable) { _setFunctionsOpen(false) }
    on_HudExpandedChanged:          if (_hudExpanded) { _setFunctionsOpen(false) }
    on_PickValidChanged:            if (!_pickValid) { globals.mapPickAction = 0 }
    // A point or a command chosen for one vehicle must not reach another one
    on_ActiveVehicleChanged:        { globals.mapPickAction = 0; _setFunctionsOpen(false) }

    // Missions show their confirmation a second later (GuidedActionConfirm.show)
    Timer { id: requestedTimer; interval: 1500; onTriggered: _root._confirmationGone() }
    Connections {
        target: _root._guided ? _root._guided.confirmDialog : null
        function onVisibleChanged() {
            if (_root._guided.confirmDialog.visible) {
                requestedTimer.stop()
            } else {
                Qt.callLater(_root._confirmationGone)
            }
        }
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
        { key: "distanceToHome", label: qsTr("To Home"),        icon: "home" },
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
    property var _compactKeys: _splitKeys(_flyViewPrefs.clusterMetricKeys)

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
        case "altitude":       return _factWithUnit(v ? v.altitudeRelative : null)
        case "amsl":           return _factWithUnit(v ? v.altitudeAMSL : null)
        case "groundSpeed":    return _factWithUnit(v ? v.groundSpeed : null)
        case "airSpeed":       return _factWithUnit(v ? v.airSpeed : null)
        case "climbRate":      return _factWithUnit(v ? v.climbRate : null)
        case "distanceToHome": return _factWithUnit(v ? v.distanceToHome : null)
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
            return t === _t.emptyValue ? t : t + "°" + _battery.temperature.units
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
        if (_linkLost) {
            return _t.textDisabled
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
            return _t.textPrimary
        }
        case "telemetryRssi": {
            if (!_activeVehicle || !_activeVehicle.radioStatus || !_activeVehicle.radioStatus.lrssi) return _t.textDisabled
            var dbm = _activeVehicle.radioStatus.lrssi.rawValue
            if (dbm === undefined || isNaN(dbm) || dbm === 0) return _t.textDisabled
            if (dbm < -95) return _t.safeCrit
            if (dbm < -85) return _t.safeWarn
            return _t.textPrimary
        }
        }
        return _valueColor(_metricValue(key) !== _t.emptyValue)
    }

    /// Detail line under a cluster value: { text, bearing }. Bearing turns the small arrow
    /// relative to the nose; NaN hides it. An empty text hides the line.
    function _metricDetail(key) {
        const v = _activeVehicle
        const line = (text, bearing) => ({ text: text, bearing: bearing === undefined ? NaN : bearing })
        switch (key) {
        case "battery":
            return line([_batteryTimeRemainingText(), _batteryVoltageText()].filter(_hasReading).join(" · "))
        case "groundSpeed": {
            const pct = v ? v.throttlePct.rawValue : NaN
            return line(isNaN(pct) ? "" : qsTr("Throttle %1%").arg(Math.round(pct)))
        }
        case "altitude": {
            const rate = v ? v.climbRate.rawValue : NaN
            if (isNaN(rate)) {
                return line("")
            }
            const still = Math.abs(rate) < 0.05
            return line((still ? "" : rate > 0 ? "↑ " : "↓ ") + Math.abs(rate).toFixed(1) + " m/s")
        }
        case "distanceToHome": {
            const home = v ? v.headingToHome.rawValue : NaN
            const far = v ? v.distanceToHome.rawValue : NaN
            const hdg = _trueHeadingDeg()
            return (isNaN(home) || isNaN(far) || far < 3) ? line("")
                    : line(Math.round(_normalizeHeading(home)) + "°", isNaN(hdg) ? NaN : home - hdg)
        }
        }
        return line("")
    }

    function _setCompactKey(index, key) {
        var arr = _compactKeys.slice()
        arr[index] = key
        _flyViewPrefs.clusterMetricKeys = arr.join(",")
    }
    function _addCompactSlot() {
        var arr = _compactKeys.slice()
        if (arr.length < 6) {
            arr.push("airSpeed")
            _flyViewPrefs.clusterMetricKeys = arr.join(",")
        }
    }
    function _removeCompactSlot(index) {
        var arr = _compactKeys.slice()
        if (arr.length > 1) {
            arr.splice(index, 1)
            _flyViewPrefs.clusterMetricKeys = arr.join(",")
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
                color: highlighted ? "#3320B2AA" : "transparent"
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
        /// SVG outline of the plate; empty = rounded rectangle
        property string outline:      ""
        /// Warning light leaking in from the lower left end
        property color glow:          "transparent"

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
                void(_root.x); void(osRoot.x); void(osRoot.y); void(osRoot.width); void(osRoot.height)
                void(_root.width); void(_root.height)
                void(glass.x); void(glass.y); void(glass.width); void(glass.height)
                void(clusterBox.y); void(expandedCard.y)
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
                visible:        glass.outline === ""
            }
            Shape {
                x:                      glass._pad
                y:                      glass._pad
                width:                  glass.width
                height:                 glass.height
                visible:                glass.outline !== ""
                preferredRendererType:  Shape.CurveRenderer
                ShapePath { strokeWidth: -1; fillColor: "#FFFFFF"; PathSvg { path: glass.outline } }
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
            blurMax:            32
            blurMultiplier:     0.5
            saturation:         0.25
            brightness:         _t.glassDim
            maskEnabled:        true
            maskSource:         glassMask
            maskThresholdMin:   0.5
            maskSpreadAtMin:    1.0
        }

        // Free outline: gradient tint, glow and edge
        Shape {
            anchors.fill:           parent
            visible:                glass.outline !== ""
            preferredRendererType:  Shape.CurveRenderer
            ShapePath {
                strokeWidth: -1
                fillGradient: LinearGradient {
                    x1: 0; y1: 0; x2: 0; y2: glass.height
                    GradientStop { position: 0; color: glass._live ? _t.glassTintTop : glass.fallbackTint }
                    GradientStop { position: 1; color: glass._live ? _t.glassTintBottom : glass.fallbackTint }
                }
                PathSvg { path: glass.outline }
            }
            ShapePath {
                strokeWidth: -1
                fillGradient: RadialGradient {
                    centerX: 0; centerY: glass.height; focalX: centerX; focalY: centerY
                    centerRadius: 240; focalRadius: 0
                    GradientStop { position: 0; color: Qt.rgba(glass.glow.r, glass.glow.g, glass.glow.b, 0.26 * glass.glow.a) }
                    GradientStop { position: 1; color: Qt.rgba(glass.glow.r, glass.glow.g, glass.glow.b, 0) }
                }
                PathSvg { path: glass.outline }
            }
            ShapePath {
                strokeWidth: 1; strokeColor: _t.glassEdge; fillColor: "transparent"
                PathSvg { path: glass.outline }
            }
        }

        // Tint + hairline edge
        Rectangle {
            visible:        glass.outline === ""
            anchors.fill:   parent
            radius:         glass.cornerRadius
            color:          glass._live ? glass.tint : glass.fallbackTint
            border.width:   1
            border.color:   _t.glassEdge
            antialiasing:   true
        }

        // Top sheen
        Rectangle {
            visible:            glass.sheen && glass.outline === ""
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
        property color  valueColor: _t.textPrimary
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

    /// Small glass button for the HUD's own controls (icon, or text when it has one).
    component GlassButton: Rectangle {
        id: gb
        property string text:           ""
        property string iconSource:     ""
        property bool   highlighted:    false
        property string accessibleName: ""
        signal triggered()

        width:              text !== "" ? Math.max(height, gbText.implicitWidth + _t.spacingUnit * 2.5) : height
        height:             _root._compactUi ? 34 : 30
        radius:             height / 2
        color:              gbMouse.containsMouse ? _t.glassButtonHover : _t.glassButton
        border.width:       activeFocus ? 2 : 1
        border.color:       activeFocus || highlighted ? _t.telemetryAccent : _t.glassEdge
        activeFocusOnTab:   true
        Keys.onReturnPressed:   triggered()
        Keys.onSpacePressed:    triggered()
        Accessible.role:        Accessible.Button
        Accessible.name:        accessibleName
        Accessible.onPressAction: triggered()

        Text {
            id:                 gbText
            anchors.centerIn:   parent
            visible:            gb.text !== ""
            text:               gb.text
            color:              gb.highlighted ? _t.telemetryAccent : _t.textPrimary
            font.family:        _t.fontFamily
            font.pixelSize:     _t.fontCaption
            font.weight:        Font.DemiBold
        }
        // Pencil as an SVG — "✎" is missing from the Android system fonts (rendered "▯").
        QGCColoredImage {
            anchors.centerIn:   parent
            visible:            gb.text === ""
            width:              _t.fontCaption * 1.15
            height:             width
            sourceSize.height:  height
            source:             gb.iconSource
            color:              _t.textPrimary
        }
        MouseArea {
            id:                 gbMouse
            anchors.centerIn:   parent
            width:              Math.max(parent.width, _root._minTouchSize)
            height:             Math.max(parent.height, _root._minTouchSize)
            hoverEnabled:       true
            cursorShape:        Qt.PointingHandCursor
            onClicked:          gb.triggered()
        }
    }

    /// One command in the ring: round button with its name below.
    component FunctionButton: Item {
        id: fb
        property string functionKey: ""
        readonly property var  _state:      _root._functionState(functionKey)
        readonly property bool _selected:   _state.action !== -1 && _root._requestedAction === _state.action

        width:              _root._functionCell
        height:             _c.fanButton + 4 + fbLabel.height
        opacity:            _state.enabled ? 1 : 0.38
        activeFocusOnTab:   _state.enabled
        // Return only: a space bar that is still down would go on to hold the slide to confirm
        Keys.onReturnPressed: (event) => { if (!event.isAutoRepeat) { _root._runFunction(functionKey) } }
        Keys.onEnterPressed:  (event) => { if (!event.isAutoRepeat) { _root._runFunction(functionKey) } }
        Keys.onLeftPressed:         nextItemInFocusChain(false).forceActiveFocus(Qt.BacktabFocusReason)
        Keys.onRightPressed:        nextItemInFocusChain(true).forceActiveFocus(Qt.TabFocusReason)
        Accessible.role:            Accessible.Button
        Accessible.name:            _state.name
        Accessible.description:     _root._functionReason(functionKey)
        Accessible.onPressAction:   _root._runFunction(functionKey)

        Rectangle {
            id:                 fbDisc
            anchors.horizontalCenter: parent.horizontalCenter
            width:              _c.fanButton
            height:             width
            radius:             width / 2
            color:              fb._selected ? _t.brandPrimary : Qt.rgba(1, 1, 1, fbMouse.containsMouse && fb._state.enabled ? 0.24 : 0.13)
            border.width:       fb.activeFocus ? 2 : 1
            border.color:       fb.activeFocus || fb._selected ? _t.telemetryAccent : Qt.rgba(1, 1, 1, 0.18)
            Behavior on color { ColorAnimation { duration: 100 } }

            Shape {
                anchors.centerIn:       parent
                width:                  24
                height:                 24
                scale:                  _c.fanButton / 48
                preferredRendererType:  Shape.CurveRenderer
                ShapePath {
                    strokeWidth: 1.7; strokeColor: _t.textPrimary; fillColor: "transparent"
                    capStyle: ShapePath.RoundCap; joinStyle: ShapePath.RoundJoin
                    PathSvg { path: _root._functionIcons[fb._state.icon] ?? "" }
                }
            }
        }
        Text {
            id:                 fbLabel
            anchors.bottom:     parent.bottom
            width:              parent.width
            height:             17
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment:  Text.AlignVCenter
            text:               fb._state.label
            color:              _t.textPrimary
            font.family:        _t.fontFamily
            font.pixelSize:     _c.label
            font.weight:        fb._selected ? Font.DemiBold : Font.Medium
            fontSizeMode:       Text.HorizontalFit
            minimumPixelSize:   10
        }
        MouseArea {
            id:             fbMouse
            anchors.fill:   parent
            hoverEnabled:   true
            cursorShape:    fb._state.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            onContainsMouseChanged: {
                if (containsMouse) {
                    askedTimer.stop()
                    _root._askedFunction = fb.functionKey
                } else if (_root._askedFunction === fb.functionKey && !askedTimer.running) {
                    _root._askedFunction = ""
                }
            }
            onClicked: {
                if (fb._state.enabled) {
                    _root._runFunction(fb.functionKey)
                } else {
                    _root._askedFunction = fb.functionKey   // there is no hover on a touch screen
                    askedTimer.restart()
                }
            }
        }
    }

    /// One read-out of the cluster: label, value with small decimals and unit, one detail line.
    component ClusterCell: Item {
        id: cc
        property string metricKey:  ""
        property int    slot:       0
        property bool   hero:       false
        property bool   alignRight: false

        readonly property string _text:     _root._metricValue(metricKey)
        readonly property color  _color:    _root._metricColor(metricKey)
        readonly property bool   _alert:    _color == _t.safeCrit
        /// ["-12", ".4", "m/s"]; anything that is not a plain number stays in one piece
        readonly property var    _parts: {
            const m = /^([-−]?\d+)(\.\d+)?\s*([^\d·:]*)$/.exec(_text)
            return m ? [m[1], m[2] || "", m[3]] : [_text, "", ""]
        }
        readonly property var    _detail:   _c.details ? _root._metricDetail(metricKey) : { text: "", bearing: NaN }
        readonly property bool   _hasBar:   _c.details && metricKey === "battery" && !isNaN(_root._batteryPercent())
        readonly property real   _valuePx:  hero ? _c.hero : _c.value

        activeFocusOnTab:           !_root._hudEditMode
        Keys.onReturnPressed:       _toggle()
        Keys.onSpacePressed:        _toggle()
        Accessible.role:            Accessible.Button
        Accessible.name:            _root._metricLabel(metricKey) + ": " + (_root._hasReading(_text) ? _text : qsTr("no data"))
                                    + (_root._linkLost ? ", " + qsTr("last data %1").arg(_root._lostSince) : "")
        Accessible.onPressAction:   _toggle()

        function _toggle() {
            if (!_root._hudEditMode) {
                _flyViewPrefs.flyHudExpanded = !_flyViewPrefs.flyHudExpanded
            }
        }

        Rectangle {
            anchors.fill:           parent
            anchors.topMargin:      _root._compactUi ? 4 : 8
            anchors.bottomMargin:   anchors.topMargin
            anchors.leftMargin:     -_c.gap / 2
            anchors.rightMargin:    -_c.gap / 2
            radius:                 _t.radiusMd
            color:                  ccMouse.containsMouse ? Qt.rgba(1, 1, 1, 0.08) : "transparent"
            border.width:           cc.activeFocus ? 2 : 0
            border.color:           _t.telemetryAccent
            Behavior on color { ColorAnimation { duration: 100 } }
        }

        MouseArea {
            id:             ccMouse
            anchors.fill:   parent
            enabled:        !_root._hudEditMode
            hoverEnabled:   enabled
            cursorShape:    Qt.PointingHandCursor
            onClicked:      cc._toggle()
        }

        // ---- reading ----
        Item {
            anchors.fill:   parent
            opacity:        1 - _root._editProgress
            visible:        opacity > 0

            Text {
                width:                  parent.width
                y:                      _c.labelLine - baselineOffset
                horizontalAlignment:    cc.alignRight ? Text.AlignRight : Text.AlignLeft
                text:                   _root._metricLabel(cc.metricKey)
                color:                  _t.textSecondary
                font.family:            _t.fontFamily
                font.pixelSize:         _c.label
                font.weight:            Font.Medium
                elide:                  Text.ElideRight
            }

            Row {
                x:                  cc.alignRight ? parent.width - width : 0
                y:                  _c.valueLine - ccInt.baselineOffset
                // Long readings (wind, times) shrink instead of running into the next cell
                scale:              Math.min(1, parent.width / Math.max(1, width))
                transformOrigin:    cc.alignRight ? Item.Right : Item.Left

                Text {
                    id:             ccInt
                    text:           cc._parts[0]
                    color:          cc._color
                    font.family:    _t.fontFamilyNumeric
                    font.pixelSize: cc._valuePx
                    font.weight:    Font.Medium
                    font.features:  { "tnum": 1 }
                }
                Text {
                    anchors.baseline: ccInt.baseline
                    text:           cc._parts[1]
                    color:          cc._color
                    font.family:    _t.fontFamilyNumeric
                    font.pixelSize: Math.round(cc._valuePx * 0.64)
                    font.weight:    Font.Medium
                    font.features:  { "tnum": 1 }
                }
                Text {
                    anchors.baseline: ccInt.baseline
                    leftPadding:    cc._parts[2] !== "" ? 4 : 0
                    text:           cc._parts[2]
                    color:          _t.textSecondary
                    font.family:    _t.fontFamilyNumeric
                    font.pixelSize: _c.unit
                }
                // Critical state has a shape as well, so it is not carried by colour alone
                Item {
                    visible:        cc._alert
                    width:          _c.label * 1.35 + 6
                    height:         ccInt.height
                    Rectangle {
                        anchors.right:          parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        width:      _c.label * 1.35
                        height:     width
                        radius:     width / 2
                        color:      _t.safeCrit
                        Text { anchors.centerIn: parent; text: "!"; color: "#FFFFFF"; font.pixelSize: _c.label; font.bold: true }
                    }
                }
            }

            Rectangle {
                visible:    cc._hasBar
                x:          cc.alignRight ? parent.width - width : 0
                y:          _c.barLine
                width:      Math.min(parent.width, 92)
                height:     3.5
                radius:     height / 2
                color:      Qt.rgba(1, 1, 1, 0.22)
                Rectangle {
                    width:  cc._hasBar ? parent.width * Math.max(0.03, Math.min(1, _root._batteryPercent() / 100)) : 0
                    height: parent.height
                    radius: height / 2
                    color:  cc._color
                }
            }

            Row {
                visible:            cc._detail.text !== ""
                x:                  cc.alignRight ? parent.width - width : 0
                y:                  _c.detailLine - detailText.baselineOffset
                spacing:            6
                scale:              Math.min(1, parent.width / Math.max(1, width))
                transformOrigin:    cc.alignRight ? Item.Right : Item.Left

                Shape {
                    visible:                !isNaN(cc._detail.bearing)
                    width:                  11
                    height:                 13
                    anchors.verticalCenter: detailText.verticalCenter
                    rotation:               visible ? cc._detail.bearing : 0
                    preferredRendererType:  Shape.CurveRenderer
                    ShapePath {
                        strokeWidth:    -1
                        fillColor:      _t.textPrimary
                        PathSvg { path: "M5.5 0L10.5 13L5.5 10L0.5 13Z" }
                    }
                }
                Text {
                    id:             detailText
                    text:           cc._detail.text
                    color:          _t.textPrimary
                    font.family:    _t.fontFamily
                    font.pixelSize: _c.detail
                    font.weight:    Font.Medium
                }
            }
        }

        // ---- picker ----
        ColumnLayout {
            anchors.left:           parent.left
            anchors.right:          parent.right
            anchors.verticalCenter: parent.verticalCenter
            visible:                _root._editProgress > 0
            enabled:                _root._hudEditMode
            opacity:                _root._editProgress
            spacing:                _t.spacingUnit * 0.4

            HudComboBox {
                Layout.fillWidth:   true
                model:              _root._catalogLabels
                currentIndex:       _root._catalogIndexOf(cc.metricKey)
                onActivated:        _root._setCompactKey(cc.slot, _root._metricCatalog[currentIndex].key)
            }
            RowLayout {
                Layout.alignment:       Qt.AlignHCenter
                visible:                _root._compactKeys.length > 1
                spacing:                _t.spacingUnit * 0.4
                Layout.minimumHeight:   _root._minTouchSize
                QGCColoredImage {
                    Layout.preferredWidth:  _t.fontMicro
                    Layout.preferredHeight: _t.fontMicro
                    sourceSize.height:      height
                    source:                 "/res/XDelete.svg"
                    color:                  _t.safeCrit
                }
                Text {
                    text:               qsTr("remove")
                    color:              _t.textPrimary
                    font.family:        _t.fontFamily
                    font.pixelSize:     _t.fontMicro
                }
                Accessible.role:        Accessible.Button
                Accessible.name:        qsTr("remove")
                Accessible.onPressAction: _root._removeCompactSlot(cc.slot)
                TapHandler { onTapped: _root._removeCompactSlot(cc.slot) }
            }
        }
    }

    /// Compass card around a see-through attitude ball. Replaces the two separate dials.
    component FlightLens: Item {
        id: lens
        property real radius:       112
        property real ballRadius:   69
        readonly property bool _full:   radius > 90
        readonly property real _k:      radius / 112
        readonly property real _ring:   radius - 9 * _k

        function _angle(fact) { return fact && !isNaN(fact.rawValue) ? fact.rawValue : 0 }
        readonly property bool _hasHdg: !isNaN(_root._trueHeadingDeg())
        readonly property real _hdg:    _hasHdg ? _root._normalizeHeading(_activeVehicle.heading.rawValue) : 0
        readonly property real _roll:   _activeVehicle ? _angle(_activeVehicle.roll) : 0
        readonly property real _pitch:  _activeVehicle ? _angle(_activeVehicle.pitch) : 0
        /// Bearing home; unknown while standing on it
        readonly property real _home: {
            const h = _activeVehicle ? _activeVehicle.headingToHome.rawValue : NaN
            const d = _activeVehicle ? _activeVehicle.distanceToHome.rawValue : NaN
            return (isNaN(h) || isNaN(d) || d < 3) ? NaN : h
        }

        width:              radius * 2
        height:             width
        Accessible.role:    Accessible.Graphic
        Accessible.name:    qsTr("Heading") + " " + _root._trueHeadingLabel()

        function _delta(a, b) { return ((a - b) % 360 + 540) % 360 - 180 }
        function _spokes(degrees, centre, outer, lengthOf) {
            let d = ""
            for (const a of degrees) {
                const s = Math.sin(a * Math.PI / 180), c = -Math.cos(a * Math.PI / 180), inner = outer - lengthOf(a)
                d += `M${centre + s * outer} ${centre + c * outer}L${centre + s * inner} ${centre + c * inner}`
            }
            return d
        }
        function _card(step, major) {
            const out = []
            for (let a = 0; a < 360; a += step) {
                if ((a % 30 === 0) === major) {
                    out.push(a)
                }
            }
            return out
        }

        // ---- compass card ----
        Shape {
            anchors.fill:           parent
            rotation:               -lens._hdg
            opacity:                lens._hasHdg ? 1 : 0.45
            preferredRendererType:  Shape.CurveRenderer
            ShapePath {
                strokeWidth: 1; strokeColor: _t.tickMinor; fillColor: "transparent"
                PathSvg { path: lens._spokes(lens._card(lens._full ? 5 : 10, false), lens.radius, lens._ring, a => (a % 10 === 0 ? 6 : 3.5) * lens._k) }
            }
            ShapePath {
                strokeWidth: 1.5; strokeColor: _t.textPrimary; fillColor: "transparent"
                PathSvg { path: lens._spokes(lens._card(30, true), lens.radius, lens._ring, () => 9 * lens._k) }
            }
        }
        // Labels stay upright: a "W" turned with the card reads as "M"
        Repeater {
            model: lens._full ? 12 : 4
            Text {
                readonly property int  _deg:        index * (lens._full ? 30 : 90)
                readonly property real _rel:        lens._delta(_deg, lens._hdg)
                readonly property bool _cardinal:   _deg % 90 === 0
                readonly property real _r:          lens._ring - (lens._full ? 19.5 : 12)
                x:                  lens.radius + Math.sin(_rel * Math.PI / 180) * _r - width / 2
                y:                  lens.radius - Math.cos(_rel * Math.PI / 180) * _r - height / 2
                visible:            lens._hasHdg && (!lens._full || Math.abs(_rel) > 25)
                                    && (isNaN(lens._home) || Math.abs(lens._delta(_deg, lens._home)) > 11)
                text:               _cardinal ? ["N", "E", "S", "W"][_deg / 90] : String(_deg / 10)
                color:              _cardinal ? _t.textPrimary : _t.textSecondary
                font.family:        _t.fontFamilyNumeric
                font.pixelSize:     lens._full ? (_cardinal ? 13 : 12) : 11
                font.weight:        _cardinal ? Font.DemiBold : Font.Medium
            }
        }
        // Way home
        Rectangle {
            readonly property real _rel: isNaN(lens._home) ? 0 : lens._delta(lens._home, lens._hdg)
            visible:    lens._hasHdg && !isNaN(lens._home)
            width:      lens._full ? 17 : 13
            height:     width
            radius:     width / 2
            color:      "#FFFFFF"
            x:          lens.radius + Math.sin(_rel * Math.PI / 180) * lens._ring - width / 2
            y:          lens.radius - Math.cos(_rel * Math.PI / 180) * lens._ring - height / 2
            Shape {
                anchors.centerIn:       parent
                width:                  9
                height:                 9
                scale:                  parent.width / 17
                preferredRendererType:  Shape.CurveRenderer
                ShapePath {
                    strokeWidth: -1; fillColor: "#12181A"
                    PathSvg { path: "M4.5 0L9 3.7V8.6H5.8V5.8H3.2V8.6H0V3.7Z" }
                }
            }
        }

        // ---- attitude ball: tinted, not painted, so the map stays visible through it ----
        Item {
            id:                 ball
            anchors.centerIn:   parent
            width:              r * 2
            height:             width
            opacity:            _hasVehicle ? 1 : 0.55

            readonly property real r:       lens.ballRadius
            readonly property real k:       r / 69
            readonly property real perDeg:  r * 0.034
            /// Offset of the horizon from the aircraft symbol, kept inside the ball. Nose down moves it up.
            readonly property real dy:      Math.max(-r * 0.94, Math.min(r * 0.94, lens._pitch * perDeg))
            /// Half of the arc below the horizon, degrees
            readonly property real half:    Math.acos(dy / r) * 180 / Math.PI

            Item {
                anchors.fill:   parent
                rotation:       -lens._roll

                Shape {
                    anchors.fill:           parent
                    preferredRendererType:  Shape.CurveRenderer
                    ShapePath {
                        strokeWidth: -1; fillColor: _t.ballSky
                        PathAngleArc { centerX: ball.r; centerY: ball.r; radiusX: ball.r; radiusY: ball.r
                                       startAngle: 90 + ball.half; sweepAngle: 360 - ball.half * 2 }
                    }
                    ShapePath {
                        strokeWidth: -1; fillColor: _t.ballGround
                        PathAngleArc { centerX: ball.r; centerY: ball.r; radiusX: ball.r; radiusY: ball.r
                                       startAngle: 90 - ball.half; sweepAngle: ball.half * 2 }
                    }
                }
                Rectangle {
                    width:                      2 * Math.sqrt(ball.r * ball.r - ball.dy * ball.dy)
                    height:                     1.5
                    anchors.horizontalCenter:   parent.horizontalCenter
                    y:                          ball.r + ball.dy - height / 2
                    color:                      _t.textPrimary
                    antialiasing:               true
                }
                Repeater {      // pitch ladder: the nine 5° rungs around the current pitch
                    model: 9
                    Item {
                        readonly property int  _deg:    (Math.round(lens._pitch / 5) + index - 4) * 5
                        readonly property real _off:    (lens._pitch - _deg) * ball.perDeg
                        readonly property bool _major:  _deg % 10 === 0
                        visible:    _deg !== 0 && Math.abs(_deg) <= 90 && Math.abs(_off) < ball.r * 0.62
                        x:          ball.r
                        y:          ball.r + _off
                        Rectangle {
                            anchors.centerIn:   parent
                            width:              ball.r * (parent._major ? 0.48 : 0.24)
                            height:             1
                            color:              _t.textSecondary
                            antialiasing:       true
                        }
                        Text {
                            visible:                lens._full && parent._major
                            x:                      ball.r * 0.24 + 5
                            anchors.verticalCenter: parent.verticalCenter
                            text:                   Math.abs(parent._deg)
                            color:                  _t.textPrimary
                            font.family:            _t.fontFamilyNumeric
                            font.pixelSize:         11
                            font.weight:            Font.Medium
                        }
                    }
                }
                Shape {         // bank pointer
                    anchors.horizontalCenter:   parent.horizontalCenter
                    y:                          8 * ball.k
                    width:                      11
                    height:                     7
                    scale:                      Math.max(0.7, ball.k)
                    preferredRendererType:      Shape.CurveRenderer
                    ShapePath { strokeWidth: -1; fillColor: _t.textPrimary; PathSvg { path: "M5.5 0L11 7H0Z" } }
                }
            }

            Rectangle {
                anchors.fill:   parent
                radius:         width / 2
                color:          "transparent"
                border.width:   1
                border.color:   _t.glassEdge
            }
            Shape {
                id:                     symbol
                anchors.fill:           parent
                preferredRendererType:  Shape.CurveRenderer
                readonly property string wings: {
                    const side = s => `M${ball.r + s * 38 * ball.k} ${ball.r}H${ball.r + s * 15 * ball.k}L${ball.r + s * 10 * ball.k} ${ball.r + 6 * ball.k}`
                    return side(-1) + side(1)
                }
                ShapePath {     // bank scale
                    strokeWidth: 1.2; strokeColor: _t.textPrimary; fillColor: "transparent"
                    PathSvg { path: lens._spokes(lens._full ? [-45, -30, -20, -10, 0, 10, 20, 30, 45] : [-30, 0, 30], ball.r, ball.r - 1, a => a % 30 === 0 ? 6 : 3.5) }
                }
                ShapePath {     // aircraft: dark casing, so it reads on sky and ground
                    strokeWidth: 4.6 * ball.k; strokeColor: "#73000000"; fillColor: "transparent"
                    capStyle: ShapePath.RoundCap; joinStyle: ShapePath.RoundJoin
                    PathSvg { path: symbol.wings }
                }
                ShapePath {
                    strokeWidth: Math.max(1.6, 2.4 * ball.k); strokeColor: "#FFFFFF"; fillColor: "transparent"
                    capStyle: ShapePath.RoundCap; joinStyle: ShapePath.RoundJoin
                    PathSvg { path: symbol.wings }
                }
            }
            Rectangle {
                anchors.centerIn:   parent
                width:              Math.max(3, 4.6 * ball.k)
                height:             width
                radius:             width / 2
                color:              "#FFFFFF"
            }
        }

        // ---- heading read-out under a fixed lubber mark ----
        Shape {
            anchors.horizontalCenter:   parent.horizontalCenter
            y:                          2 * lens._k
            width:                      10
            height:                     6
            scale:                      Math.max(0.7, lens._k)
            preferredRendererType:      Shape.CurveRenderer
            ShapePath { strokeWidth: -1; fillColor: _t.textPrimary; PathSvg { path: "M0 0H10L5 6Z" } }
        }
        Text {
            visible:                    lens._full
            anchors.horizontalCenter:   parent.horizontalCenter
            anchors.horizontalCenterOffset: lens._hasHdg ? 3 : 0
            y:                          19
            text:                       lens._hasHdg ? String(_root._trueHeadingDeg() % 360).padStart(3, "0") + "°" : _t.emptyValue
            color:                      _t.textPrimary
            font.family:                _t.fontFamilyNumeric
            font.pixelSize:             17
            font.weight:                Font.DemiBold
            font.features:              { "tnum": 1 }
        }
    }

    // Tap outside HUD to collapse expanded details. Passive: the press is handed on to
    // the map underneath, so a tap collapses the card AND still reaches the map.
    // Keyboard users cannot tap outside to dismiss the card; Escape does the same.
    Shortcut {
        sequence:   "Escape"
        enabled:    _hudExpanded || _hudEditMode || _functionsOpen || _picking
        onActivated: {
            globals.mapPickAction = 0
            _root._setFunctionsOpen(false)
            _flyViewPrefs.flyHudExpanded = false
            _root._hudEditMode = false
        }
    }

    Shortcut {
        sequences:  ["H", "ჰ"]    // second one: Georgian keyboard layout
        onActivated: _flyViewPrefs.flyHudExpanded = !_flyViewPrefs.flyHudExpanded
    }

    Shortcut {
        sequences:  ["F", "ფ"]    // second one: Georgian keyboard layout
        enabled:    _root.visible && _root._functionsAvailable
        onActivated: {
            _root._setFunctionsOpen(!_root._functionsOpen)
            if (_root._functionsOpen) {
                for (let i = 0; i < functionRepeater.count; i++) {
                    if (functionRepeater.itemAt(i).activeFocusOnTab) {
                        functionRepeater.itemAt(i).forceActiveFocus(Qt.ShortcutFocusReason)
                        break
                    }
                }
            }
        }
    }

    // Tap outside the ring closes it. Over the map the tap ends here, or it would also open the
    // map's own menu; the tool strip and the engineer panel at the sides still get theirs.
    MouseArea {
        anchors.fill:   parent
        visible:        _functionsOpen && osRoot.visible
        z:              QGroundControl.zOrderWidgets + 1
        onPressed: (mouse) => {
            _root._setFunctionsOpen(false)
            mouse.accepted = !parentToolInsets || (mouse.x > parentToolInsets.leftEdgeCenterInset
                                                   && mouse.x < width - parentToolInsets.rightEdgeCenterInset)
        }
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
        anchors.bottomMargin:   dockBottomMargin
        // Centered, but pushed right of anything docked on the bottom-left (the video/map
        // PiP) so the two never overlap on narrow screens. Desktop: usually just centered.
        property real _leftClear: (parentToolInsets ? parentToolInsets.leftEdgeBottomInset : 0) + _margin * 0.5
        Behavior on _leftClear { NumberAnimation { duration: _t.motionPanel; easing.type: Easing.OutCubic } }
        // And left of the engineer panel when it reaches down to this row
        readonly property real _rightClearTarget: Math.max(_margin * 0.5, parentToolInsets ? parentToolInsets.rightEdgeBottomInset : 0)
        property real _rightClear: _rightClearTarget
        Behavior on _rightClear { NumberAnimation { duration: _t.motionPanel; easing.type: Easing.OutCubic } }

        // The two end widths do not depend on the animation, so the card content is laid
        // out once at its final width and never re-wraps while the panel moves.
        readonly property int  _side:           Math.ceil(_root._compactKeys.length / 2)
        readonly property real _clusterWidth:   2 * (_c.pad + _side * _c.cell + (_side - 1) * _c.gap + _c.lens + 10)
        readonly property real _collapsedWidth: Math.min(_root.width - _margin * 2, _clusterWidth)
        readonly property real _openWidth:      Math.max(_collapsedWidth,
                                                         Math.min(_root.width - _margin * 2.5 - _rightClearTarget,
                                                                  ScreenTools.defaultFontPixelWidth * _t.hudExpandedMaxWidthEm))
        x:                      Math.max(Math.min((_root.width - width) / 2, _root.width - width - _rightClear),
                                         Math.min(_leftClear, Math.max(0, _root.width - width)))
        // Cluster and expanded card share this width, so both edges line up.
        width:                  _root._lerp(_collapsedWidth, _openWidth, _root._openProgress)
        height:                 osColumn.implicitHeight
        // Show on mobile/touch too — otherwise the stock TelemetryValuesBar is
        // disabled in this fork and the operator gets no telemetry panel at all.
        visible:                true
        z:                      QGroundControl.zOrderWidgets + 2

        // ---- Instrument cluster: one glass outline, a slab with a round lens in the middle ----
        HoverHandler { id: clusterHover }

        // Edit / Done and "+": they sit above the slab's right half, also when the lens is folded away.
        Row {
            x:                  osRoot.width - width - _c.pad * 0.5
            y:                  clusterBox.slabTop - height - _t.spacingUnit
            z:                  3
            spacing:            _t.spacingUnit
            layoutDirection:    Qt.RightToLeft
            visible:            !_root._functionsOpen
            opacity:            (_root._hudEditMode || _root._compactUi || clusterHover.hovered
                                 || editToggle.activeFocus) ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: 140 } }

            GlassButton {
                id:             editToggle
                text:           _root._hudEditMode ? qsTr("Done") : ""
                iconSource:     "/InstrumentValueIcons/edit-pencil.svg"
                highlighted:    _root._hudEditMode
                accessibleName: _root._hudEditMode ? qsTr("Done") : qsTr("Edit telemetry")
                onTriggered:    _root._hudEditMode = !_root._hudEditMode
            }
            GlassButton {
                visible:        _root._hudEditMode && _root._compactKeys.length < 6
                text:           "+"
                accessibleName: qsTr("add metric")
                onTriggered:    _root._addCompactSlot()
            }
        }

        // ---- Flight functions: a half ring of glass behind the cluster ----
        Item {
            id:         functionFan
            readonly property real outer:   _c.fanOuter
            readonly property real inner:   _c.lens + 12
            width:      outer * 2
            height:     outer
            x:          (osRoot.width - width) / 2
            y:          clusterBox.y + clusterBox.height - _c.lens - outer
            visible:    _root._functionsProgress > 0
            opacity:    _root._functionsProgress

            /// Half ring standing on two rounded feet
            readonly property string outline: {
                const O = outer, I = inner, a = 18, b = _c.shoulder + 4, cx = O
                const xo = Math.sqrt((O - a) * (O - a) - a * a), xi = Math.sqrt((I + b) * (I + b) - b * b)
                const to = O / (O - a), ti = I / (I + b)
                return `M${cx - xo} ${O}A${a} ${a} 0 0 1 ${cx - xo * to} ${O - a * to}`
                     + `A${O} ${O} 0 0 1 ${cx + xo * to} ${O - a * to}A${a} ${a} 0 0 1 ${cx + xo} ${O}`
                     + `H${cx + xi}A${b} ${b} 0 0 1 ${cx + xi * ti} ${O - b * ti}`
                     + `A${I} ${I} 0 0 0 ${cx - xi * ti} ${O - b * ti}A${b} ${b} 0 0 1 ${cx - xi} ${O}Z`
            }

            GlassBackdrop {
                anchors.fill:   parent
                outline:        functionFan.outline
                fallbackTint:   _t.glassDockFallback
            }

            // The ring keeps its taps; a tap in the corners next to it closes it
            MouseArea {
                anchors.fill:   parent
                onClicked: (mouse) => {
                    if (Math.hypot(mouse.x - functionFan.outer, mouse.y - functionFan.outer) > functionFan.outer) {
                        _root._setFunctionsOpen(false)
                    }
                }
            }

            Repeater {
                id:     functionRepeater
                model:  _root._functionKeys.length  // the buttons stay when Arm becomes Disarm
                delegate: FunctionButton {
                    readonly property real _angle:  (index - (functionRepeater.count - 1) / 2) * _root._functionStep
                    // They slide out from the lens with the ring
                    readonly property real _radius: _root._lerp(functionFan.inner, _c.fanRing, _root._functionsProgress)
                    functionKey:    _root._functionKeys[index] ?? ""
                    x:              functionFan.outer + Math.sin(_angle) * _radius - width / 2
                    y:              functionFan.outer - Math.cos(_angle) * _radius - height / 2
                }
            }
        }

        // Why the dimmed function under the pointer is not possible
        Rectangle {
            readonly property string _reason: _root._askedFunction === "" ? "" : _root._functionReason(_root._askedFunction)
            anchors.horizontalCenter: parent.horizontalCenter
            y:              functionFan.y - height - _t.spacingUnit
            z:              4
            width:          Math.min(reasonText.implicitWidth + 28, _root.width - 24)
            height:         reasonText.height + 14
            radius:         Math.min(height / 2, 18)
            color:          _t.toastFill
            border.width:   1
            border.color:   _t.glassEdge
            visible:        _root._functionsOpen && _reason !== ""
            Text {
                id:                     reasonText
                anchors.centerIn:       parent
                width:                  Math.min(implicitWidth, _root.width - 52)
                text:                   parent._reason
                color:                  _t.textPrimary
                horizontalAlignment:    Text.AlignHCenter
                wrapMode:               Text.WordWrap
                font.family:            _t.fontFamily
                font.pixelSize:         _t.fontCaption
            }
        }

        // Tab above the lens: opens the functions, and says what a map point is awaited for
        Rectangle {
            id:                 functionTab
            anchors.horizontalCenter: parent.horizontalCenter
            y:                  Math.min(clusterBox.slabTop, clusterBox.height - clusterBox.lensRadius * 2) - height - _t.spacingUnit
            z:                  3
            width:              tabRow.implicitWidth + 24
            height:             _root._compactUi ? 34 : 30
            radius:             height / 2
            color:              tabMouse.containsMouse ? _t.glassButtonHover : _t.glassButton
            border.width:       activeFocus || _root._picking ? 2 : 1
            border.color:       activeFocus || _root._picking ? _t.telemetryAccent : _t.glassEdge
            visible:            _root._functionsAvailable && !_root._functionsOpen
            activeFocusOnTab:   true
            Keys.onReturnPressed:       activate()
            Keys.onEnterPressed:        activate()
            Accessible.role:            Accessible.Button
            Accessible.name:            _root._picking ? tabText.text + ". " + qsTr("Cancel") : qsTr("Flight functions")
            Accessible.onPressAction:   activate()

            function activate() {
                if (_root._picking) {
                    globals.mapPickAction = 0
                } else {
                    _root._setFunctionsOpen(true)
                }
            }

            Row {
                id:                 tabRow
                anchors.centerIn:   parent
                spacing:            8
                Text {
                    id:             tabText
                    text:           !_root._picking ? qsTr("Functions")
                                    : globals.mapPickAction === _root._guided?.actionOrbit ? qsTr("Tap the centre of the orbit on the map")
                                                                                           : qsTr("Tap the point on the map")
                    color:          _t.textPrimary
                    font.family:    _t.fontFamily
                    font.pixelSize: _t.fontCaption
                    font.weight:    Font.DemiBold
                }
                Shape {
                    width:                  12
                    height:                 12
                    anchors.verticalCenter: parent.verticalCenter
                    preferredRendererType:  Shape.CurveRenderer
                    ShapePath {
                        strokeWidth: 1.8; strokeColor: _t.textPrimary; fillColor: "transparent"
                        capStyle: ShapePath.RoundCap; joinStyle: ShapePath.RoundJoin
                        PathSvg { path: _root._picking ? "M2 2L10 10M10 2L2 10" : "M1.5 8.5L6 4L10.5 8.5" }
                    }
                }
            }
            MouseArea {
                id:                 tabMouse
                anchors.centerIn:   parent
                width:              Math.max(parent.width, _root._minTouchSize)
                height:             _root._minTouchSize
                hoverEnabled:       true
                cursorShape:        Qt.PointingHandCursor
                onClicked:          functionTab.activate()
            }
        }

        ColumnLayout {
            id:                 osColumn
            width:              parent.width
            // Gaps live in the item margins: a fixed spacing made the panel jump by one
            // unit in the last frame, when the collapsed card left the layout.
            spacing:            0

            Item {
                id:                     clusterBox
                Layout.fillWidth:       true
                Layout.preferredHeight: slabTop + slabHeight

                readonly property int  _count:      _root._compactKeys.length
                readonly property int  _leftCount:  Math.ceil(_count / 2)
                readonly property int  _side:       Math.max(1, _leftCount)
                /// Pickers are taller than the read-outs; the slab grows on the edit clock.
                readonly property real slabHeight:  _root._lerp(_c.slab, Math.max(_c.slab, _root._minTouchSize * 2 + _t.spacingUnit * 3), _root._editProgress)
                readonly property real lensRadius:  _c.lens * _root._instrumentReveal
                readonly property real slabTop:     Math.max(0, lensRadius * 2 - slabHeight)
                readonly property real halfGap:     _root._lerp(_c.gap / 2, _c.lens + 10, _root._instrumentReveal)
                readonly property real cellWidth:   Math.max(10, (width / 2 - _c.pad - halfGap - (_side - 1) * _c.gap) / _side)

                function _publishCompactHeight() {
                    // Only at rest: intermediate heights would resize the PiP during the animation
                    if (_root._openProgress === 0 && _root._editProgress === 0 && height > 0) {
                        _root.hudCompactDockHeight = Math.round(height * 0.68)
                    }
                }
                onHeightChanged:        _publishCompactHeight()
                Component.onCompleted:  _publishCompactHeight()
                Connections {
                    target: _root
                    function on_OpenProgressChanged() { clusterBox._publishCompactHeight() }
                    function on_EditProgressChanged() { clusterBox._publishCompactHeight() }
                }

                /// Slab with the lens growing out of it through two soft shoulders.
                readonly property string outline: {
                    const w = width, top = slabTop, bot = slabTop + slabHeight, r = Math.min(_c.corner, slabHeight / 2)
                    if (w <= r * 2) {
                        return "M0 0Z"
                    }
                    const end = `A${r} ${r} 0 0 1 ${w} ${top + r}V${bot - r}A${r} ${r} 0 0 1 ${w - r} ${bot}H${r}`
                              + `A${r} ${r} 0 0 1 0 ${bot - r}V${top + r}A${r} ${r} 0 0 1 ${r} ${top}Z`
                    const R = lensRadius, cx = w / 2, cy = bot - R
                    const f = Math.min(_c.shoulder, top)
                    if (f < 0.5) {
                        return `M${r} ${top}H${w - r}` + end
                    }
                    const dx = Math.sqrt(Math.max(0, (R + f) * (R + f) - Math.pow(cy - (top - f), 2)))
                    const k = R / (R + f), ax = k * dx, ay = cy + k * (top - f - cy)
                    return `M${r} ${top}H${cx - dx}A${f} ${f} 0 0 0 ${cx - ax} ${ay}`
                         + `A${R} ${R} 0 0 1 ${cx + ax} ${ay}A${f} ${f} 0 0 0 ${cx + dx} ${top}H${w - r}` + end
                }

                GlassBackdrop {
                    anchors.fill:   parent
                    z:              -1
                    outline:        clusterBox.outline
                    fallbackTint:   _t.glassDockFallback
                    // The glass warms up only when it is time to come back, not from the first amber digit
                    glow:           _root._batteryColor() == _t.safeCrit ? _t.safeCrit
                                    : !_root._linkLost && _root._batteryPercent() <= 30 ? _t.safeWarn : "transparent"
                }

                // Without a link the numbers below are old ones: say how old, beside them
                Rectangle {
                    objectName:     "hud_lastData"
                    x:              _c.corner
                    y:              clusterBox.slabTop - height - _t.spacingUnit
                    width:          lastDataText.implicitWidth + 20
                    height:         lastDataText.implicitHeight + 10
                    radius:         height / 2
                    color:          _t.glassButton
                    border.width:   1
                    border.color:   _t.safeWarn
                    visible:        _root._linkLost && !_root._functionsOpen && !_root._hudEditMode
                    Text {
                        id:                 lastDataText
                        anchors.centerIn:   parent
                        text:               qsTr("last data %1").arg(_root._lostSince)
                        color:              _t.safeWarn
                        font.family:        _t.fontFamily
                        font.pixelSize:     _t.fontCaption
                        font.weight:        Font.Medium
                    }
                }

                FlightLens {
                    id:                         flightLens
                    anchors.horizontalCenter:   parent.horizontalCenter
                    anchors.bottom:             parent.bottom
                    transformOrigin:            Item.Bottom
                    radius:                     _c.lens
                    ballRadius:                 _c.ball
                    visible:                    _root._instrumentReveal > 0
                    opacity:                    _root._instrumentReveal
                    scale:                      Math.max(0.01, _root._instrumentReveal)

                    MouseArea {
                        anchors.fill:   parent
                        enabled:        _root._functionsAvailable
                        cursorShape:    enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                        // Round target: the square's corners belong to the map
                        onPressed: (mouse) => {
                            mouse.accepted = Math.hypot(mouse.x - width / 2, mouse.y - height / 2) <= flightLens.radius
                        }
                        onClicked:      _root._setFunctionsOpen(!_root._functionsOpen)
                    }
                }

                Repeater {
                    model: _root._compactKeys
                    delegate: ClusterCell {
                        readonly property bool _left:   index < clusterBox._leftCount
                        readonly property int  _pos:    _left ? index : index - clusterBox._leftCount
                        readonly property int  _last:   (_left ? clusterBox._leftCount : clusterBox._count - clusterBox._leftCount) - 1
                        slot:           index
                        metricKey:      modelData
                        width:          clusterBox.cellWidth
                        height:         clusterBox.slabHeight
                        y:              clusterBox.slabTop
                        x:              _left ? clusterBox.width / 2 - clusterBox.halfGap - (_last + 1 - _pos) * width - (_last - _pos) * _c.gap
                                              : clusterBox.width / 2 + clusterBox.halfGap + _pos * (width + _c.gap)
                        // Flight values hug the lens, the outer ones line up with the slab's ends
                        hero:           _left ? _pos === _last : _pos === 0
                        alignRight:     _left ? hero : (!hero && _pos === _last)
                    }
                }
            }

            Rectangle {
                id:                     expandedCard
                clip:                   true
                // Also shown while editing so the expanded-metric pickers are
                // reachable from the (collapsed-position) pencil button.
                property real _targetHeight: Math.min(expandedBody.implicitHeight + _t.spacingUnit * 4, _root._maxCardHeight)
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
                    anchors.topMargin:          _t.spacingUnit * 2
                    anchors.horizontalCenter:   parent.horizontalCenter
                    width:              osRoot._openWidth - _c.pad * 2
                    height:             expandedCard._targetHeight - _t.spacingUnit * 4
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

                    GridLayout {
                        Layout.fillWidth:   true
                        visible:            _root._missionNavVisible()
                        columns:            2
                        columnSpacing:      _t.spacingUnit * 2

                        MetricRow {
                            Layout.fillWidth:       true
                            Layout.preferredWidth:  1
                            label:                  qsTr("WP Distance")
                            valueText:              _root._factWithUnit(
                                _activeVehicle ? _activeVehicle.distanceToNextWP : null)
                            iconType:               "radar"
                        }
                        MetricRow {
                            Layout.fillWidth:       true
                            Layout.preferredWidth:  1
                            label:                  qsTr("WP Heading")
                            valueText:              _root._headingLabel(
                                _activeVehicle ? _activeVehicle.headingToNextWP : null)
                            iconType:               "radar"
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
                                    color: latLonRow._copied ? _t.safeOk : _t.textPrimary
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
                                    color: latLonRow._copied ? _t.safeOk : _t.textPrimary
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
                                Layout.fillWidth:       true
                                Layout.preferredWidth:  1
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
