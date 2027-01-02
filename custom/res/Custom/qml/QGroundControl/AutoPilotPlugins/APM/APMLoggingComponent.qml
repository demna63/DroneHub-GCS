import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

import Custom

/// ArduPilot log: when it is written, where, and what it can answer after the flight. Upstream generates this file from
/// VehicleConfig/APMLogging.VehicleConfig.json; the section names come from there, so the sidebar and the page say the same.
StagedSetupPage {
    id:             configPage
    pageComponent:  pageComponent

    FactPanelController { id: controller }
    StagedFacts { id: stagedFacts; panel: controller }

    Component {
        id: pageComponent

        Item {
            id:     page
            width:  availableWidth
            height: column.implicitHeight + configPage.bottomSpace

            /// One section of the sidebar, or "" for the whole page
            property string sectionIdFilter: ""

            readonly property var  _stage:      QGroundControl.corePlugin.stagedParameters
            readonly property var  _storage:    stagedFacts.view("LOG_BACKEND_TYPE")
            readonly property var  _disarmed:   stagedFacts.view("LOG_DISARMED")
            readonly property var  _replay:     stagedFacts.view("LOG_REPLAY")
            readonly property var  _groups:     stagedFacts.view("LOG_BITMASK")
            readonly property bool _recording:  !_storage || _storage.rawValue !== 0
            /// Bits of LOG_BACKEND_TYPE: 1 card, 2 over MAVLink, 4 flash chip
            readonly property bool _onVehicle:  !_storage || (_storage.rawValue & 5) !== 0

            /// The bits differ between the vehicles: MASK_LOG_* in defines.h. A plane with lift motors is a plane there
            readonly property var _questions: {
                const vehicle = controller.vehicle
                const noise = { text: qsTr("Noise and the notch filter"), needs: vehicle.fixedWing || vehicle.vtol || vehicle.rover ? [[19]] : [[19, 18]],
                                has: (stagedFacts.view("INS_LOG_BAT_MASK")?.rawValue ?? 0) > 0 }
                if (vehicle.fixedWing || vehicle.vtol) {
                    return [{ text: qsTr("PID tuning"), needs: [[0, 20]] }, { text: qsTr("Vibrations"), needs: [[7]] }, noise,
                            { text: qsTr("Motors and battery"), needs: [[9], [13]] }, { text: qsTr("GPS and compass"), needs: [[2], [10]] }]
                }
                if (vehicle.rover) {
                    return [{ text: qsTr("PID tuning"), needs: [[0]] }, { text: qsTr("Vibrations"), needs: [[7]] }, noise,
                            { text: qsTr("Motors and battery"), needs: [[9], [14]] }, { text: qsTr("GPS and compass"), needs: [[2], [11]] }]
                }
                if (vehicle.multiRotor || vehicle.sub) {
                    // Without the fast attitude the copter writes the PID ten times a second
                    return [{ text: qsTr("PID tuning"), needs: [[0], [12]] }, { text: qsTr("Vibrations"), needs: [[7, 18, 19]] }, noise,
                            { text: qsTr("Motors and battery"), needs: [[9], [10]] }, { text: qsTr("GPS and compass"), needs: [[2], [13]] }]
                }
                return []
            }

            function _t(text) { return qsTranslate("APMLogging.VehicleConfig.json", text) }
            function _staged(name) {
                const fact = stagedFacts.fact(name)
                return void(_stage.revision), !!fact && _stage.contains(fact)
            }

            function sectionVisible(sectionId) { return true }
            function _shown(sectionId) { return sectionIdFilter === "" || sectionIdFilter === sectionId }

            ColumnLayout {
                id:         column
                spacing:    0
                width:      configPage.pageWidth

                LogStrip {
                    objectName:         "loggingSetup_strip"
                    Layout.fillWidth:   true
                    Layout.topMargin:   Math.round(ScreenTools.defaultFontPixelHeight * 0.5)
                    visible:            page._shown("Storage") || page._shown("Options")
                    recording:          page._recording
                    always:             !!page._disarmed && page._disarmed.rawValue !== 0
                    // With the replay data ArduPilot keeps one file
                    splits:             (stagedFacts.view("LOG_FILE_DSRMROT")?.rawValue ?? 0) !== 0 && !(page._replay && page._replay.rawValue !== 0)
                    staged:             ["LOG_BACKEND_TYPE", "LOG_DISARMED", "LOG_FILE_DSRMROT", "LOG_REPLAY"].some(name => page._staged(name))
                }

                ParamSection {
                    Layout.fillWidth:   true
                    visible:            page._shown("Storage")
                    heading:            page._t("Storage")

                    ParamFlags {
                        Layout.fillWidth:   true
                        label:              page._t("Logging backends")
                        fact:               stagedFacts.fact("LOG_BACKEND_TYPE")
                    }
                    ParamNote {
                        visible:    !page._onVehicle
                        warning:    true
                        text:       page._recording ? qsTr("The log goes only over the link: nothing stays on the vehicle, and without a link there is no log")
                                                    : qsTr("No storage is chosen: after the flight there is nothing to look at")
                    }
                    LogQuestions {
                        objectName:         "loggingSetup_questions"
                        Layout.fillWidth:   true
                        visible:            page._recording && !!fact && questions.length > 0
                        heading:            qsTr("What the log will show")
                        fact:               stagedFacts.fact("LOG_BITMASK")
                        questions:          page._questions
                    }
                    ParamFlags {
                        Layout.fillWidth:   true
                        Layout.topMargin:   Math.round(ScreenTools.defaultFontPixelHeight * 0.4)
                        label:              page._t("Logged data groups")
                        fact:               stagedFacts.fact("LOG_BITMASK")
                        description:        page._groups && (page._groups.rawValue & (1 << 19)) !== 0 ? qsTr("Raw IMU makes the files much larger") : ""
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        divider:            true
                        label:              page._t("Maximum retained log files")
                        fact:               stagedFacts.fact("LOG_MAX_FILES")
                        description:        qsTr("Then the numbers start again. Works after a reboot")
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        label:              page._t("Minimum free space (MB)")
                        fact:               stagedFacts.fact("LOG_FILE_MB_FREE")
                        description:        qsTr("More than your largest log")
                    }
                }

                ParamSection {
                    Layout.fillWidth:   true
                    visible:            page._shown("Rate Limits")
                    heading:            page._t("Rate Limits")

                    ParamNote { text: qsTr("0: no limit. For PID and noise leave it at 0, a limit leaves out samples") }
                    ParamNumber {
                        Layout.fillWidth:   true
                        label:              page._t("Maximum file logging rate (Hz)")
                        fact:               stagedFacts.fact("LOG_FILE_RATEMAX")
                        description:        page._unused(1)
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        label:              page._t("Maximum block logging rate (Hz)")
                        fact:               stagedFacts.fact("LOG_BLK_RATEMAX")
                        description:        page._unused(4)
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        label:              page._t("Maximum MAVLink stream rate (Hz)")
                        fact:               stagedFacts.fact("LOG_MAV_RATEMAX")
                        description:        page._unused(2)
                    }
                }

                ParamSection {
                    Layout.fillWidth:   true
                    visible:            page._shown("Options")
                    heading:            page._t("Options")

                    ParamChoice {
                        Layout.fillWidth:   true
                        label:              page._t("Log while disarmed")
                        fact:               stagedFacts.fact("LOG_DISARMED")
                        description:        Number(value) !== 0 ? qsTr("Shows what happens on the ground too. The files get large") : ""
                    }
                    ParamChoice {
                        Layout.fillWidth:   true
                        label:              page._t("Rotate log file on disarm/rearm")
                        fact:               stagedFacts.fact("LOG_FILE_DSRMROT")
                    }
                    ParamChoice {
                        Layout.fillWidth:   true
                        label:              page._t("Log extra data for EKF replay")
                        fact:               stagedFacts.fact("LOG_REPLAY")
                        caution:            Number(value) !== 0 && !!page._disarmed && page._disarmed.rawValue === 0
                        description:        caution ? qsTr("The replay also needs the data before arming: turn on logging while disarmed") : ""
                    }
                    ParamOptions {
                        Layout.fillWidth:   true
                        label:              page._t("EKF3 logging verbosity")
                        fact:               stagedFacts.fact("EK3_LOG_LEVEL")
                        raw:                true
                        options:            ["Full logging", "XKF4 scaled innovations only", "XKF4 and GSF", "Disabled"]
                                                .map((name, level) => ({ text: page._t(name), value: level, on: stagedFacts.view("EK3_LOG_LEVEL")?.rawValue === level }))
                    }
                }
            }

            function _unused(storage) { return _storage && (_storage.rawValue & storage) === 0 ? qsTr("Not used: this storage is off") : "" }
        }
    }
}
