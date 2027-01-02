import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

import Custom

/// Sends the telemetry of the vehicle to a support engineer. LinkManager can start this, but not stop it.
SetupPage {
    id:             supportPage
    pageComponent:  pageComponent

    /// Theme.inSettingsPage(): controls take the size of the settings pages
    readonly property bool flatSettingsGroups: true

    Component {
        id: pageComponent

        Item {
            width:  availableWidth
            height: column.implicitHeight

            readonly property var   _hostFact:      QGroundControl.settingsManager.mavlinkSettings.forwardMavlinkAPMSupportHostName
            readonly property bool  _forwarding:    QGroundControl.linkManager.mavlinkSupportForwardingEnabled
            /// UDPConfiguration.addHost() takes "host" or "host:port". The default ends in ":xxxx": such a link
            /// sends nothing, and another one can only be started after a restart
            readonly property bool  _complete: {
                const match = /^[^\s:]+(?::(\d{1,5}))?$/.exec(host.textField.text.trim())
                return !!match && (match[1] === undefined || (Number(match[1]) > 0 && Number(match[1]) < 65536))
            }

            ColumnLayout {
                id:         column
                spacing:    0
                width:      Math.min(availableWidth - ScreenTools.defaultFontPixelWidth, ScreenTools.defaultFontPixelHeight * 50)

                ParamSection {
                    Layout.fillWidth:   true
                    heading:            qsTr("Remote Support")

                    ParamNote {
                        text: qsTr("Sends the telemetry of the vehicle over the internet to a support engineer. Ask the engineer for the address and the port")
                    }
                    SettingTextField {
                        id:                         host
                        objectName:                 "remoteSupport_host"
                        Layout.fillWidth:           true
                        visible:                    _hostFact.userVisible
                        enabled:                    !_forwarding
                        label:                      qsTr("Host name:")
                        description:                ""
                        fact:                       _hostFact
                        textFieldPreferredWidth:    Math.min(Math.round(column.width * 0.55), ScreenTools.defaultFontPixelHeight * 20)
                    }
                    ParamNote {
                        objectName: "remoteSupport_incomplete"
                        visible:    !_forwarding && !_complete
                        text:       qsTr("Put the port that the engineer gave you after the colon")
                    }
                    SettingButton {
                        objectName:         "remoteSupport_connect"
                        Layout.topMargin:   Math.round(ScreenTools.defaultFontPixelHeight * 0.5)
                        visible:            !_forwarding
                        enabled:            _complete
                        text:               qsTr("Connect")
                        onClicked: {
                            // The typed address is saved when the field loses the focus
                            host.textField.focus = false
                            QGroundControl.linkManager.createMavlinkForwardingSupportLink()
                        }
                    }
                    ParamNote {
                        objectName: "remoteSupport_forwarding"
                        visible:    _forwarding
                        warning:    true
                        text:       qsTr("Forwarding traffic: Mavlink traffic will keep being forwarded until application restarts")
                    }
                }
            }
        }
    }
}
