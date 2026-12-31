import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// The links to the active vehicle as the engine sees them (EngineState): which one is used, how much of what the vehicle sends gets
/// lost there, and what is known of it. Nothing here says that a link is good: that is never known.
SettingsGroupLayout {
    id:         list
    heading:    qsTr("Links to the vehicle")
    visible:    _ways.length > 0

    readonly property var _state:   QGroundControl.corePlugin.engineState
    readonly property var _vehicle: QGroundControl.multiVehicleManager.activeVehicle
    readonly property var _known:   _state && _vehicle ? _state.vehicles[_vehicle.id] : undefined
    readonly property var _ways:    _known ? _known.ways : []

    Repeater {
        model: list._ways
        delegate: ColumnLayout {
            required property var modelData
            Layout.fillWidth:   true
            spacing:            0

            QGCLabel {
                Layout.fillWidth:   true
                text:               modelData.main && list._ways.length > 1 ? qsTr("%1 (in use)").arg(modelData.name) : modelData.name
                textFormat:         Text.PlainText
                elide:              Text.ElideRight
                font.bold:          modelData.main
            }
            QGCLabel {
                Layout.fillWidth:   true
                text:               modelData.loss < 0 ? modelData.text
                                                       : modelData.text + ". " + qsTr("Receive loss: %1%").arg(modelData.loss)
                textFormat:         Text.PlainText
                wrapMode:           Text.Wrap
                color:              modelData.heard ? Theme.textSecondary : Theme.warning
            }
        }
    }
}
