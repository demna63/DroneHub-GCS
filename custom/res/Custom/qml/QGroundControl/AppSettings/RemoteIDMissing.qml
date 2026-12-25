/****************************************************************************
 * DroneHub GCS — Settings > Remote ID: broadcasts that are on without an ID to send.
 *
 * An empty ID goes out as an empty message, which no receiver can use, and nothing else says so.
 * Added to the page by custom/patches/RemoteID-missing-ids.patch.
 ****************************************************************************/

import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

import Custom

ColumnLayout {
    id: root

    Layout.fillWidth:   true
    spacing:            0
    visible:            _basicMissing || _operatorMissing

    readonly property var  _rid:             QGroundControl.settingsManager.remoteIDSettings
    readonly property bool _eu:              _rid.region.rawValue === RemoteIDSettings.RegionOperation.EU
    readonly property bool _basicMissing:    _rid.sendBasicID.rawValue && _rid.basicID.valueString.trim() === ""
    readonly property bool _operatorMissing: _rid.sendOperatorID.rawValue
                                             && (_eu ? _rid.operatorIDEU : _rid.operatorIDFAA).valueString.trim() === ""

    ParamNote {
        warning:    true
        visible:    root._basicMissing
        text:       qsTr("Basic ID is broadcast but empty. Enter the serial number or registration of the vehicle, or switch the broadcast off.")
    }
    ParamNote {
        warning:    true
        visible:    root._operatorMissing
        text:       qsTr("Operator ID is broadcast but empty. Enter it, or switch the broadcast off.")
    }
}
