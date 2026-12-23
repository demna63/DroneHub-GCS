import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// Typed value: number or text.
SettingRow {
    id: root

    property alias textField:               field
    property real  textFieldPreferredWidth: -1

    SettingField {
        id:                     field
        fact:                   root.fact
        Layout.preferredWidth:  root.textFieldPreferredWidth > 0 ? root.textFieldPreferredWidth : Math.round(150 * root._k)
        Layout.minimumWidth:    Math.round(110 * root._k)
        Layout.fillWidth:       root.textFieldPreferredWidth > 0
        Layout.maximumWidth:    root.textFieldPreferredWidth > 0 ? root.textFieldPreferredWidth : Math.round(150 * root._k)
    }
}
