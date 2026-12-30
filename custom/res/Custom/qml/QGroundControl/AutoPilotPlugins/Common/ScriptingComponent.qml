import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls
import QGroundControl.FactControls

import Custom

/// ArduPilot Lua scripts: the files on the vehicle, a restart of the scripts without a reboot, their
/// parameters, and what they say. Parameters are staged; the restart and the files act at once.
StagedSetupPage {
    id:             scriptingPage
    pageComponent:  pageComponent

    FactPanelController { id: controller }
    StagedFacts { id: stagedFacts; panel: controller }

    Component {
        id: pageComponent

        Item {
            id:     root
            width:  availableWidth
            height: column.implicitHeight + scriptingPage.bottomSpace

            readonly property string scriptRoot:        "/APM/scripts/"
            readonly property var    luaNameFilters:    [ qsTr("Lua Scripts (*.lua)"), qsTr("All Files (*)") ]
            readonly property var    _vehicle:          QGroundControl.multiVehicleManager.activeVehicle
            readonly property bool   _armed:            !!_vehicle && _vehicle.armed
            /// What the vehicle has, not what waits to be written: the files are there only when it runs
            readonly property var    _enabledFact:      stagedFacts.fact("SCR_ENABLE")
            readonly property bool   _enabled:          !!_enabledFact && Number(_enabledFact.rawValue) !== 0
            readonly property real   _k:                ScreenTools.defaultFontPixelHeight / 16
            /// Kept of the messages, the oldest go first
            readonly property int    _mostMessages:     100
            // What a script says itself (gcs:send_text) looks like any other message of the vehicle, so all are shown first.
            // The other choice leaves only what the Lua system of ArduPilot says: errors of a script, memory, restarts
            property bool            _onlyScripts:      false
            property int             _fromLua:          0       ///< how many of `messages` the Lua system has said

            /// Parameters of the scripting itself and the ones a script reads. Shown when the vehicle has them
            readonly property var _settings: [
                "SCR_HEAP_SIZE", "SCR_VM_I_COUNT", "SCR_DEBUG_OPTS", "SCR_DIR_DISABLE", "SCR_THD_PRIORITY",
                "SCR_USER1", "SCR_USER2", "SCR_USER3", "SCR_USER4", "SCR_USER5", "SCR_USER6"
            ]

            readonly property var filteredEntries: {
                const names = []
                const entries = ftpController.directoryEntries
                for (let i = 0; i < entries.length; i++) {
                    const entry = entries[i]
                    if (entry && entry.length >= 2 && entry.charAt(0) === "F") {
                        names.push(entry.slice(1).split("\t")[0])
                    }
                }
                return names
            }

            function fullRemotePath(filename) {
                return scriptRoot + filename
            }

            function fileNameFromPath(path) {
                if (!path) {
                    return ""
                }
                const parts = path.replace(/\\/g, "/").split("/")
                return parts[parts.length - 1]
            }

            function refreshDirectoryList() {
                ftpController.listDirectory(scriptRoot)
            }

            /// MAV_CMD_SCRIPTING (42701) with SCRIPTING_CMD_STOP_AND_RESTART (3), to the autopilot
            function restartScripts() {
                if (!_vehicle || _armed) {
                    return
                }
                // ArduPilot says "Scripting: stopped" and then "Scripting: restarted", both as critical messages
                // (AP_Scripting.cpp). Here they are the answer to this button and no errors: they stay in the list below, and
                // are not shown as errors of the vehicle, each once. Everything else it says is, as "Unable to allocate memory"
                // The vehicle sleeps until its next script is due and sees the order only then: with a script that runs every 5 s
                // "stopped" came up to 4.7 s after the order, and "restarted" a second after that (measured, ArduCopter 4.7.3).
                // So "stopped" has two minutes, and the time of "restarted" begins when "stopped" has come
                mainWindow.expectVehicleMessage(/Scripting: stopped/, 120000, { "pattern": /Scripting: restarted/, "msecs": 10000 })
                _vehicle.sendCommand(1, 42701, true, 3)
                statusText.text = qsTr("Restart was sent to the vehicle")
            }

            /// ArduPilot begins what its scripting says with one of these
            function fromScripting(text) {
                return /^(lua|scripting)\b/i.test(text)
            }

            Component.onCompleted: {
                if (_enabled) {
                    refreshDirectoryList()
                }
            }

            on_EnabledChanged: {
                if (_enabled) {
                    refreshDirectoryList()
                } else {
                    statusText.text = ""
                }
            }

            Connections {
                target: root._vehicle

                function onTextMessageReceived(sysid, componentid, severity, text, description) {
                    // The newest one first: the list is at the end of the page, and what has just come must not be below 200 others
                    if (messages.count >= root._mostMessages) {
                        if (messages.get(messages.count - 1).script) {
                            root._fromLua--
                        }
                        messages.remove(messages.count - 1)
                    }
                    const fromLua = root.fromScripting(text)
                    if (fromLua) {
                        root._fromLua++
                    }
                    messages.insert(0, {
                        "stamp":    Qt.formatTime(new Date(), "hh:mm:ss"),
                        "body":     text,
                        "severity": severity,
                        "script":   fromLua
                    })
                }
            }

            ListModel { id: messages }

            FTPController {
                id: ftpController

                onUploadComplete: (remotePath, error) => {
                    if (error.length > 0) {
                        statusText.text = error
                    } else {
                        statusText.text = qsTr("Upload succeeded: %1").arg(remotePath)
                        root.refreshDirectoryList()
                    }
                }

                onDownloadComplete: (filePath, error) => {
                    if (error.length > 0) {
                        statusText.text = error
                    } else {
                        statusText.text = qsTr("Download succeeded: %1").arg(filePath)
                    }
                }

                onDeleteComplete: (remotePath, error) => {
                    if (error.length > 0) {
                        statusText.text = error
                    } else {
                        statusText.text = qsTr("Delete succeeded: %1").arg(remotePath)
                        root.refreshDirectoryList()
                    }
                }
            }

            QGCPalette { id: qgcPal; colorGroupEnabled: true }

            ColumnLayout {
                id:         column
                spacing:    0
                width:      scriptingPage.pageWidth

                ParamSection {
                    Layout.fillWidth:   true
                    heading:            qsTr("Scripting")

                    ParamSwitch {
                        Layout.fillWidth:   true
                        label:              qsTr("Enable Scripting")
                        description:        qsTr("Requires vehicle reboot")
                        fact:               root._enabledFact
                    }
                    ParamNote {
                        visible:    root._enabledFact === null
                        text:       qsTr("Scripting is not supported by this version of firmware.")
                    }
                }

                ParamSection {
                    Layout.fillWidth:   true
                    visible:            root._enabled
                    heading:            qsTr("Scripts on the vehicle")

                    ParamNote {
                        id:         statusText
                        visible:    text !== ""
                        text:       ftpController.errorString
                    }

                    Flow {
                        Layout.fillWidth:   true
                        Layout.topMargin:   Math.round(6 * root._k)
                        spacing:            ScreenTools.defaultFontPixelHeight
                        enabled:            !ftpController.busy

                        QGCButton {
                            text:       qsTr("Upload")
                            iconSource: "/res/Upload.svg"
                            onClicked: {
                                uploadDialog.folder = QGroundControl.settingsManager.appSettings.missionSavePath
                                uploadDialog.openForLoad()
                            }
                        }

                        Repeater {
                            model: root.filteredEntries

                            Rectangle {
                                width:          button.checked ? deleteIcon.x + deleteIcon.width + button.rightPadding : button.width
                                height:         button.height
                                radius:         button.backRadius
                                border.width:   button.showBorder ? 1 : 0
                                border.color:   button.background.border.color
                                color:          qgcPal.buttonHighlight

                                QGCColoredImage {
                                    id:                     downloadIcon
                                    anchors.leftMargin:     button.leftPadding
                                    anchors.left:           parent.left
                                    anchors.verticalCenter: button.verticalCenter
                                    width:                  height
                                    height:                 button._iconHeight
                                    fillMode:               Image.PreserveAspectFit
                                    source:                 "/res/Download.svg"
                                    color:                  button.textColor
                                    visible:                button.checked

                                    QGCMouseArea {
                                        fillItem: parent
                                        onClicked: {
                                            downloadDialog.defaultSuffix = "lua"
                                            downloadDialog.title = qsTr("Download %1").arg(modelData)
                                            downloadDialog.fileToDownload = modelData
                                            downloadDialog.folder = QGroundControl.settingsManager.appSettings.missionSavePath
                                            downloadDialog.openForLoad()
                                        }
                                    }
                                }

                                QGCButton {
                                    id:                 button
                                    anchors.left:       checked ? downloadIcon.right : parent.left
                                    anchors.leftMargin: checked ? leftPadding : 0
                                    text:               modelData
                                    checkable:          true
                                }

                                QGCColoredImage {
                                    id:                     deleteIcon
                                    anchors.left:           button.right
                                    anchors.leftMargin:     button.rightPadding
                                    anchors.verticalCenter: button.verticalCenter
                                    width:                  height
                                    height:                 button._iconHeight
                                    fillMode:               Image.PreserveAspectFit
                                    source:                 "/res/TrashCan.svg"
                                    color:                  button.textColor
                                    visible:                button.checked

                                    QGCMouseArea {
                                        fillItem: parent
                                        onClicked: {
                                            const confirm = qsTr("Are you sure you want to delete the script \"%1\"? This action cannot be undone.").arg(modelData)
                                            QGroundControl.showMessageDialog(scriptingPage, qsTr("Delete Lua Script"), confirm, Dialog.Ok | Dialog.Cancel, function() {
                                                if (!ftpController.deleteFile(root.fullRemotePath(modelData))) {
                                                    const deleteError = ftpController.errorString.length > 0 ? ftpController.errorString : qsTr("Delete failed")
                                                    QGroundControl.showMessageDialog(scriptingPage, qsTr("Lua Delete"), deleteError)
                                                }
                                            })
                                        }
                                    }
                                }
                            }
                        }
                    }

                    RowLayout {
                        Layout.fillWidth:   true
                        Layout.topMargin:   Math.round(12 * root._k)
                        spacing:            Math.round(10 * root._k)

                        SettingButton {
                            text:       qsTr("Refresh list")
                            enabled:    !ftpController.busy
                            onClicked:  root.refreshDirectoryList()
                        }
                        SettingButton {
                            text:       qsTr("Restart scripts")
                            enabled:    !ftpController.busy && !!root._vehicle && !root._armed
                            onClicked:  root.restartScripts()
                        }
                        SettingButton {
                            text:       qsTr("Cancel Operation")
                            visible:    ftpController.busy
                            onClicked:  ftpController.cancelActiveOperation()
                        }
                        Item { Layout.fillWidth: true }
                    }

                    ParamNote {
                        visible:    ftpController.busy
                        text:       qsTr("Transferring... %1%").arg(Math.round(ftpController.progress * 100))
                    }
                    ParamNote {
                        warning:    root._armed
                        text:       root._armed ? qsTr("Scripts cannot be restarted while the vehicle is armed.")
                                                : qsTr("Restart stops every script and starts them again from the files on the vehicle.")
                    }
                }

                ParamSection {
                    Layout.fillWidth:   true
                    visible:            root._enabledFact !== null
                    heading:            qsTr("Script settings")

                    Repeater {
                        model: root._settings

                        ParamNumber {
                            required property string modelData

                            Layout.fillWidth:   true
                            fact:               stagedFacts.fact(modelData)
                            label:              modelData
                            description:        fact ? fact.shortDescription : ""
                        }
                    }
                }

                ParamSection {
                    Layout.fillWidth:   true
                    heading:            qsTr("Messages")

                    ParamNote { text: qsTr("Messages that arrive while this page is open. Nothing is kept after it is closed.") }
                    ParamNote { text: qsTr("What a script says itself looks like any other message of the vehicle, so it is only in the list of all messages.") }

                    RowLayout {
                        Layout.fillWidth:   true
                        spacing:            Math.round(10 * root._k)

                        SettingButton {
                            text:       root._onlyScripts ? qsTr("Show all messages") : qsTr("Show only messages of the Lua system")
                            onClicked:  root._onlyScripts = !root._onlyScripts
                        }
                        SettingButton {
                            text:       qsTr("Clear")
                            enabled:    messages.count > 0
                            onClicked:  { messages.clear(); root._fromLua = 0 }
                        }
                        Item { Layout.fillWidth: true }
                    }

                    ParamNote {
                        visible:    (root._onlyScripts ? root._fromLua : messages.count) === 0
                        text:       qsTr("No messages yet")
                    }

                    Repeater {
                        model: messages

                        Text {
                            required property string stamp
                            required property string body
                            required property int    severity
                            required property bool   script

                            text:                   stamp + "  " + body
                            Layout.fillWidth:       true
                            Layout.preferredWidth:  1
                            Layout.topMargin:       Math.round(3 * root._k)
                            visible:                !root._onlyScripts || script
                            // MAV_SEVERITY: 0 to 3 are errors, 4 is a warning
                            color:                  severity <= 3 ? Theme.danger : severity === 4 ? Theme.warning : Theme.textOnGlass
                            wrapMode:               Text.Wrap
                            font.family:            Theme.fontFamilyUi
                            font.pixelSize:         Math.round(14 * root._k)
                            textFormat:             Text.PlainText
                        }
                    }
                }
            }

            QGCFileDialog {
                id:             uploadDialog
                title:          qsTr("Select Lua script to upload")
                nameFilters:    root.luaNameFilters

                onAcceptedForLoad: (file) => {
                    if (!file) {
                        close()
                        return
                    }
                    let fileName = root.fileNameFromPath(file)
                    if (fileName.length === 0) {
                        close()
                        return
                    }
                    if (!fileName.toLowerCase().endsWith(".lua")) {
                        fileName = fileName + ".lua"
                    }
                    if (!ftpController.uploadFile(file, root.fullRemotePath(fileName))) {
                        const uploadError = ftpController.errorString.length > 0 ? ftpController.errorString : qsTr("Upload failed")
                        QGroundControl.showMessageDialog(scriptingPage, qsTr("Lua Upload"), uploadError)
                    }
                    close()
                }
            }

            QGCFileDialog {
                id:             downloadDialog
                title:          qsTr("Save Lua Script")
                nameFilters:    root.luaNameFilters
                selectFolder:   true

                property string fileToDownload

                onAcceptedForLoad: (folder) => {
                    if (!folder) {
                        close()
                        return
                    }
                    if (!ftpController.downloadFile(root.fullRemotePath(fileToDownload), folder, fileToDownload)) {
                        const downloadError = ftpController.errorString.length > 0 ? ftpController.errorString : qsTr("Download failed")
                        QGroundControl.showMessageDialog(scriptingPage, qsTr("Lua Download"), downloadError)
                    }
                    close()
                }
            }
        }
    }
}
