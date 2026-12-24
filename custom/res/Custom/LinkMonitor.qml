pragma Singleton

import QtQuick

import QGroundControl

/// Share of MAVLink messages lost over the last seconds on the way from the active vehicle. The
/// percentage that QGC keeps covers the whole connection: it goes on showing a bad start for minutes
/// and hides a link that has just become bad.
QtObject {
    id: monitor

    /// 0...100, NaN while there is too little to judge
    property real lossPercent: NaN
    readonly property bool poor:    lossPercent >= 5
    readonly property bool bad:     lossPercent >= 20

    readonly property int _window:  5       // seconds
    readonly property int _minimum: 20      // messages
    readonly property var _vehicle: QGroundControl.multiVehicleManager.activeVehicle
    property var _samples: []

    on_VehicleChanged: {
        _samples = []
        lossPercent = NaN
    }

    readonly property Timer _timer: Timer {
        interval:   1000
        repeat:     true
        running:    !!monitor._vehicle
        onTriggered: {
            const now = { received: Number(monitor._vehicle.mavlinkReceivedCount), lost: Number(monitor._vehicle.mavlinkLossCount) }
            const samples = monitor._samples
            samples.push(now)
            if (samples.length > monitor._window + 1) {
                samples.shift()
            }
            const lost = now.lost - samples[0].lost
            const total = now.received - samples[0].received + lost
            // The counters start again when the link does
            monitor.lossPercent = lost >= 0 && total >= monitor._minimum ? Math.min(100, lost * 100 / total) : NaN
        }
    }
}
