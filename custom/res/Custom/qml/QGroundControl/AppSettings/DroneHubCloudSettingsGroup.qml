/****************************************************************************
 * DroneHub GCS — dronehub.ge Cloud group for Settings → Telemetry.
 *
 * Injected into the generated TelemetrySettings page as a "component" entry
 * (custom/patches/AppSettings-dhgm-telemetry.patch), like the DHGM group.
 * Off by default. The API token is stored in the app settings file (QSettings);
 * the field masks it and it never appears in the log or the status line.
 ****************************************************************************/

import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls
import QGroundControl.FactControls

SettingsGroupLayout {
    id: root

    Layout.fillWidth:   true
    heading:            qsTr("dronehub.ge Cloud")
    headingDescription: qsTr("Sends live telemetry (position, altitude, speed, battery, flight mode) of the active vehicle to dronehub.ge over HTTPS. Off by default.")

    /// DroneHubCloudSettings lives on CustomPlugin, not SettingsManager, so it cannot be a generated control.
    readonly property var  _cloud:   QGroundControl.corePlugin.droneHubCloudSettings
    readonly property bool _enabled: _cloud ? _cloud.enabled.rawValue : false

    visible: _cloud !== null && _cloud !== undefined

    FactCheckBoxSlider {
        Layout.fillWidth:   true
        text:               qsTr("Send telemetry to dronehub.ge")
        fact:               root._cloud ? root._cloud.enabled : null
    }

    LabelledFactTextField {
        Layout.fillWidth:           true
        textFieldPreferredWidth:    ScreenTools.defaultFontPixelWidth * 34
        label:                      qsTr("Server URL (https://)")
        fact:                       root._cloud ? root._cloud.serverUrl : null
    }

    LabelledFactTextField {
        id:                         tokenField
        Layout.fillWidth:           true
        textFieldPreferredWidth:    ScreenTools.defaultFontPixelWidth * 34
        label:                      qsTr("API token")
        fact:                       root._cloud ? root._cloud.apiKey : null
        textField.echoMode:         showToken.checked ? TextInput.Normal : TextInput.Password
    }

    QGCCheckBox {
        id:     showToken
        text:   qsTr("Show token")
        checked: false
    }

    LabelledFactTextField {
        Layout.fillWidth:           true
        textFieldPreferredWidth:    ScreenTools.defaultFontPixelWidth * 8
        label:                      qsTr("Upload rate (Hz)")
        fact:                       root._cloud ? root._cloud.rateHz : null
        enabled:                    root._enabled
    }

    RowLayout {
        Layout.fillWidth:   true
        spacing:            ScreenTools.defaultFontPixelWidth

        QGCLabel {
            text: qsTr("Status")
        }

        QGCLabel {
            Layout.fillWidth:   true
            horizontalAlignment: Text.AlignRight
            wrapMode:           Text.WordWrap
            text:               QGroundControl.corePlugin.droneHubCloudStatus
            color:              root._enabled ? qgcPal.text : qgcPal.colorGrey
        }
    }

    QGCPalette { id: qgcPal }
}
