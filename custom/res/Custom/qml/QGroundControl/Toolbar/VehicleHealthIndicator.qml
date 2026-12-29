/****************************************************************************
 * DroneHub GCS — aggregated vehicle health (toolbar diagnostics drawer).
 ****************************************************************************/

import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls
import QGroundControl.Toolbar

import Custom

Item {
    id:             control
    objectName:     "vehicleHealth"
    width:          statusRow.width
    anchors.top:    parent.top
    anchors.bottom: parent.bottom

    property bool showIndicator: true

    property var  _activeVehicle:   QGroundControl.multiVehicleManager.activeVehicle
    property var  _videoManager:    QGroundControl.videoManager
    property var  _videoSettings:   QGroundControl.settingsManager.videoSettings
    property bool _linkLost:        _activeVehicle
                                    ? _activeVehicle.vehicleLinkManager.communicationLost
                                    : false
    property var  _battery:         (_activeVehicle && _activeVehicle.batteries.count > 0)
                                    ? _activeVehicle.batteries.get(0) : null
    property int  _batteryPct:      (_battery && !isNaN(_battery.percentRemaining.rawValue))
                                    ? Math.round(_battery.percentRemaining.rawValue) : -1
    /// The percentage and the voltage contradict each other: one of them is wrong
    readonly property string _batteryMismatch: _activeVehicle ? QGroundControl.corePlugin.batteryWatch.mismatchText : ""
    property bool _batteryNoVoltage: _battery && _battery.voltage.rawValue < 0.5   // NaN (unknown) compares false
    property bool _rcDataValid:     _activeVehicle
                                    && _activeVehicle.rcRSSI.rawValue > 0
                                    && _activeVehicle.rcRSSI.rawValue <= 100
    property int  _gpsLock:           (_activeVehicle && _activeVehicle.gps.lock.rawValue !== undefined)
                                    ? _activeVehicle.gps.lock.rawValue : -1
    property int  _gpsCount:          (_activeVehicle && !isNaN(_activeVehicle.gps.count.rawValue))
                                    ? _activeVehicle.gps.count.rawValue : -1
    property real _gpsHdop:           (_activeVehicle && !isNaN(_activeVehicle.gps.hdop.rawValue))
                                    ? _activeVehicle.gps.hdop.rawValue : NaN
    property bool _videoLive:         _videoSettings.streamEnabled.rawValue
                                    && _videoManager.hasVideo
                                    && _videoManager.decoding

    readonly property int _levelOk:   0
    readonly property int _levelWarn:   1
    readonly property int _levelCrit:   2
    readonly property int _levelIdle:   3

    readonly property int _linkLevel: LinkMonitor.bad ? _levelCrit : LinkMonitor.poor ? _levelWarn : _levelOk
    /// The loss is the worst news: say it instead of a bare "Warn"
    readonly property bool _showLoss: !_linkLost && _linkLevel !== _levelOk && _linkLevel === _worstLevel

    readonly property int _batteryLevel: _batteryNoVoltage ? _levelWarn
                                            : _batteryPct < 0 ? _levelOk : _batteryPct < 25 ? _levelCrit : _batteryPct < 50 || _batteryMismatch ? _levelWarn : _levelOk
    readonly property int _rcLevel:     !_rcDataValid ? _levelOk
                                            : _activeVehicle.rcRSSI.rawValue < 30 ? _levelCrit : _activeVehicle.rcRSSI.rawValue < 60 ? _levelWarn : _levelOk
    readonly property int _gpsLevel:    _gpsLock <= 0 ? _levelCrit
                                            : _gpsCount < 6 || (!isNaN(_gpsHdop) && _gpsHdop > 2.0) ? _levelWarn : _levelOk
    /// Stays here until the geofence is right again: arming with the RC transmitter goes past the app
    readonly property string _fenceWarning: _activeVehicle ? QGroundControl.corePlugin.fenceCheck.warning : ""
    /// The last upload brought only a part of the plan to the vehicle. Stays until all of it is there
    readonly property string _planWarning: _activeVehicle ? _activeVehicle.planWarning : ""
    /// Stays until every parameter is there. The app keeps asking for them
    readonly property string _parameterWarning: _activeVehicle ? _activeVehicle.parameterManager.loadWarning : ""
    readonly property int _worstLevel:  !_activeVehicle ? _levelIdle
                                            : _linkLost || _fenceWarning !== "" || _planWarning !== "" ? _levelCrit
                                            : Math.max(_linkLevel, _batteryLevel, _rcLevel, _gpsLevel, _parameterWarning !== "" ? _levelWarn : _levelOk)

    /// What the light stands for, in words; empty when all is well
    readonly property string _reasons: {
        if (!_activeVehicle) {
            return ""
        }
        const list = []
        if (_linkLost || _linkLevel !== _levelOk) {
            list.push(qsTr("Link") + ": " + _linkSummary())
        }
        if (_planWarning !== "") {
            list.push(_planWarning)
        }
        if (_fenceWarning !== "") {
            list.push(_fenceWarning)
        }
        if (_parameterWarning !== "") {
            list.push(_parameterWarning)
        }
        if (_batteryLevel !== _levelOk) {
            list.push(qsTr("Battery") + ": " + _batterySummary() + (_batteryMismatch ? "\n" + _batteryMismatch : ""))
        }
        if (_gpsLevel !== _levelOk) {
            list.push(qsTr("GPS") + ": " + _gpsSummary())
        }
        if (_rcLevel !== _levelOk) {
            list.push(qsTr("RC link") + ": " + _rcSummary())
        }
        return list.join("\n")
    }

    function _shortLabel() {
        if (_planWarning !== "" && !_linkLost) {
            return qsTr("Plan")
        }
        if (_fenceWarning !== "" && !_linkLost) {
            return qsTr("Geofence")
        }
        if (_showLoss) {
            return qsTr("Loss %1%").arg(Math.round(LinkMonitor.lossPercent))
        }
        if (_parameterWarning !== "" && _worstLevel === _levelWarn) {
            return qsTr("Parameters")
        }
        switch (_worstLevel) {
        case _levelOk:   return qsTr("OK")
        case _levelWarn: return qsTr("Warn")
        case _levelCrit: return qsTr("Crit")
        default:         return "—"
        }
    }

    function _statusColor() {
        switch (_worstLevel) {
        case _levelOk:   return qgcPal.colorGreen
        case _levelWarn: return qgcPal.colorOrange
        case _levelCrit: return qgcPal.colorRed
        default:         return Qt.darker(qgcPal.text, 1.8)
        }
    }

    function _gpsSummary() {
        if (!_activeVehicle) {
            return qsTr("No vehicle")
        }
        if (_gpsLock <= 0) {
            return qsTr("No GPS lock")
        }
        var text = _gpsCount >= 0 ? (_gpsCount + " " + qsTr("sats")) : qsTr("Locked")
        if (!isNaN(_gpsHdop)) {
            text += " · HDOP " + _activeVehicle.gps.hdop.valueString
        }
        return text
    }

    function _linkSummary() {
        if (!_activeVehicle) {
            return qsTr("No vehicle")
        }
        return _linkLost ? qsTr("Link lost") : LinkMonitor.poor ? qsTr("Loss %1%").arg(Math.round(LinkMonitor.lossPercent)) : qsTr("Link OK")
    }

    function _rcSummary() {
        if (!_activeVehicle) {
            return qsTr("No vehicle")
        }
        if (!_activeVehicle.supports.radio) {
            return qsTr("Not supported")
        }
        return _rcDataValid ? (_activeVehicle.rcRSSI.rawValue + "%") : qsTr("No data")
    }

    function _batterySummary() {
        if (_batteryNoVoltage) {
            return _battery.voltage.valueString + " " + _battery.voltage.units
        }
        if (!_battery || _batteryPct < 0) {
            return qsTr("No data")
        }
        return _batteryPct + "%"
    }

    function _videoSummary() {
        if (!_videoSettings.streamEnabled.rawValue) {
            return qsTr("Disabled")
        }
        if (!_videoManager.hasVideo) {
            return qsTr("Not compiled")
        }
        if (_videoLive) {
            return qsTr("Live")
        }
        return qsTr("Waiting")
    }

    QGCPalette { id: qgcPal }

    Component {
        id: healthPage

        ToolIndicatorPage {
            showExpand: false

            contentComponent: SettingsGroupLayout {
                heading: qsTr("Vehicle health")

                // It dims the flight behind it: forgotten, it goes away by itself
                HoverHandler { id: healthHover }
                Timer {
                    interval:       20000
                    running:        !healthHover.hovered
                    onTriggered:    mainWindow.closeIndicatorDrawer()
                }

                QGCLabel {
                    Layout.fillWidth:   true
                    visible:            text !== ""
                    text:               control._reasons
                    color:              control._statusColor()
                    font.weight:        Font.Medium
                    wrapMode:           Text.WordWrap
                }
                LabelledLabel {
                    label:      qsTr("Link")
                    labelText:  control._linkSummary()
                }
                LabelledLabel {
                    label:      qsTr("Flight mode")
                    labelText:  _activeVehicle ? _activeVehicle.flightMode : qsTr("No vehicle")
                }
                LabelledLabel {
                    label:      qsTr("Armed")
                    labelText:  !_activeVehicle ? qsTr("No vehicle")
                                    : (_activeVehicle.armed ? qsTr("Yes") : qsTr("No"))
                }
                LabelledLabel {
                    label:      qsTr("GPS")
                    labelText:  control._gpsSummary()
                }
                LabelledLabel {
                    label:      qsTr("RC link")
                    labelText:  control._rcSummary()
                }
                LabelledLabel {
                    label:      qsTr("Battery")
                    labelText:  control._batterySummary()
                }
                LabelledLabel {
                    label:      qsTr("Video")
                    labelText:  control._videoSummary()
                }
            }
        }
    }

    Row {
        id:             statusRow
        anchors.top:    parent.top
        anchors.bottom: parent.bottom
        spacing:        ScreenTools.defaultFontPixelWidth / 2

        Rectangle {
            width:              height
            height:             parent.height * 0.55
            anchors.verticalCenter: parent.verticalCenter
            radius:             width / 2
            color:              control._statusColor()
            opacity:            _worstLevel === _levelIdle ? 0.45 : 1.0
        }

        Text {
            anchors.verticalCenter: parent.verticalCenter
            text:                   control._shortLabel()
            color:                  control._statusColor()
            font.family:            Theme.fontFamilyUi
            font.pixelSize:         Theme.fontCaption + 2
            font.weight:            Font.Medium
        }
    }

    MouseArea {
        anchors.fill:   parent
        onClicked:      mainWindow.showIndicatorDrawer(healthPage, control)
    }
}
