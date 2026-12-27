pragma Singleton

import QtQuick

import QGroundControl

/// Share of MAVLink messages lost over the last seconds on the way from the active vehicle (LinkLossMonitor).
QtObject {
    /// 0...100, NaN while there is too little to judge
    readonly property real lossPercent: QGroundControl.corePlugin.linkLoss.lossPercent
    readonly property bool poor:        lossPercent >= 5
    readonly property bool bad:         lossPercent >= 20
}
