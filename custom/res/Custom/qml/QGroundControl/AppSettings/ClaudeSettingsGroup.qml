/****************************************************************************
 * DroneHub GCS — Application Settings > Claude.
 *
 * Switches the local connection on (McpServer), installs the extension for the Claude desktop app and
 * lists what Claude asked. Off by default. The page is added by custom/patches/Claude-settings-page.patch.
 ****************************************************************************/

import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

import Custom

ColumnLayout {
    id: root

    Layout.fillWidth:   true
    spacing:            Math.round(ScreenTools.defaultFontPixelHeight * 1.7)

    /// ClaudeSettings lives on CustomPlugin, not SettingsManager, so it cannot be a generated control.
    readonly property var  _plugin:  QGroundControl.corePlugin
    property string _installMessage: ""

    SettingsGroupLayout {
        Layout.fillWidth:   true
        heading:            qsTr("Connection to Claude")

        SettingSwitch {
            Layout.fillWidth:   true
            text:               qsTr("Connect to Claude")
            description:        qsTr("Claude on this computer can read the vehicle's state, parameters, messages, mission and list of logs, suggest parameter values and draft missions. Only you send them to the vehicle. It cannot arm or fly.")
            fact:               root._plugin.claudeSettings ? root._plugin.claudeSettings.enabled : null
        }

        SettingRow {
            Layout.fillWidth:   true
            label:              qsTr("Status")
            description:        qsTr("Other computers and other user accounts cannot use this connection. What Claude reads, the position included, is sent to Claude over the internet.")

            Text {
                Layout.maximumWidth:    root.width * 0.45
                text:                   root._plugin.claudeStatus
                color:                  root._plugin.claudeConnected ? Theme.telemetryAccent : Theme.textPrimary
                font.family:            Theme.fontFamilyUi
                font.pixelSize:         ScreenTools.defaultFontPixelHeight * 0.92
                font.weight:            Font.Medium
                wrapMode:               Text.WordWrap
                horizontalAlignment:    Text.AlignRight
            }
        }
    }

    SettingsGroupLayout {
        Layout.fillWidth:   true
        heading:            qsTr("Claude desktop app")

        SettingRow {
            Layout.fillWidth:   true
            label:              qsTr("DroneHub GCS extension")
            description:        root._installMessage !== "" ? root._installMessage
                                    : qsTr("Install it once, then ask Claude about the vehicle in any chat, for example: why does it not arm?")

            SettingButton {
                text:       qsTr("Install in Claude")
                onClicked:  root._installMessage = root._plugin.installClaudeExtension()
            }
        }
    }

    SettingsGroupLayout {
        Layout.fillWidth:   true
        heading:            qsTr("What Claude asked")
        visible:            root._plugin.claudeActivity.length > 0

        Repeater {
            model: root._plugin.claudeActivity.slice(0, 12)

            SettingRow {
                required property var modelData
                Layout.fillWidth:   true
                label:              root._toolName(modelData.tool)
                description:        modelData.error

                Text {
                    text:           modelData.time
                    color:          Theme.textOnGlassQuiet
                    font.family:    Theme.fontFamilyNumeric
                    font.pixelSize: ScreenTools.defaultFontPixelHeight * 0.88
                    font.features:  { "tnum": 1 }
                }
            }
        }
    }

    function _toolName(tool) {
        switch (tool) {
        case "get_vehicle_status":  return qsTr("Vehicle status")
        case "get_parameters":      return qsTr("Parameters")
        case "get_telemetry":       return qsTr("Telemetry")
        case "get_messages":        return qsTr("Vehicle messages")
        case "get_mission":         return qsTr("Mission")
        case "list_logs":           return qsTr("List of logs")
        case "suggest_parameters":  return qsTr("Suggested parameter values")
        case "get_suggestions":     return qsTr("Changes waiting for you")
        case "withdraw_suggestions": return qsTr("Withdrew suggestions")
        case "draft_mission":       return qsTr("Drafted a mission")
        default:                    return tool
        }
    }
}
