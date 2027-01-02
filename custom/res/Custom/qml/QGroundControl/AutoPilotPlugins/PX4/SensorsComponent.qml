import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls
import QGroundControl.AutoPilotPlugins.PX4

import Custom

/// PX4: calibration of the sensors, and how the autopilot and the external compasses are mounted. A calibration writes
/// into the vehicle by itself; the mounting waits for "Write to vehicle" as on the other pages.
StagedSetupPage {
    id:             sensorsPage
    pageComponent:  sensorsPageComponent

    readonly property real _k: ScreenTools.defaultFontPixelHeight / 16

    Component {
        id: sensorsPageComponent

        Item {
            id:     page
            width:  sensorsPage.pageWidth
            height: content.height + sensorsPage.bottomSpace

            /// One of the ids of SensorsComponent::sectionIds(), which are not translated; empty for all of them
            property string sectionIdFilter: ""
            onSectionIdFilterChanged: {
                // What the last calibration has said belongs to its sensor
                controller.resetSidesToIdle()
                if (!controller.calibrationActive) {
                    _ended = false
                }
            }

            function sectionVisible(sectionId) {
                const options = QGroundControl.corePlugin.options
                switch (sectionId) {
                case "Compass":         return !_noCompass && options.showSensorCalibrationCompass
                case "Gyroscope":       return options.showSensorCalibrationGyro
                case "Accelerometer":   return options.showSensorCalibrationAccel
                case "Level Horizon":   return options.showSensorCalibrationLevel
                case "Airspeed":        return vehicleComponent.airspeedCalSupported && options.showSensorCalibrationAirspeed
                case "Orientations":    return !options.sensorsHaveFixedOrientation
                default:                return true
                }
            }
            /// Whether a section belongs to what is shown now
            function _shows(sectionId) {
                return !controller.calibrationActive && (sectionIdFilter === "" || sectionIdFilter === sectionId) && sectionVisible(sectionId)
            }

            readonly property var  _stage:          QGroundControl.corePlugin.stagedParameters
            readonly property var  _boardRotation:  stagedFacts.fact("SENS_BOARD_ROT")
            readonly property bool _noCompass:      _raw("SYS_HAS_MAG", 1) === 0
            readonly property bool _accelDone:      _raw("CAL_ACC0_ID", 0) !== 0
            readonly property bool _gyroDone:       _raw("CAL_GYRO0_ID", 0) !== 0

            /// The compasses that the vehicle has: { index, external, rotation }. A rotation below zero marks an internal one
            readonly property var _compasses: {
                const found = []
                for (let i = 0; stagedFacts.fact(`CAL_MAG${i}_ID`) !== null; i++) {
                    if (!_noCompass && _raw(`CAL_MAG${i}_ID`, 0) !== 0) {
                        found.push({ index: i, external: _raw(`CAL_MAG${i}_ROT`, -1) >= 0, rotation: stagedFacts.fact(`CAL_MAG${i}_ROT`) })
                    }
                }
                return found
            }

            /// What the vehicle has now
            function _raw(name, missing) {
                const fact = stagedFacts.fact(name)
                return fact ? Number(fact.rawValue) : missing
            }

            // ---- The calibration that runs, or the last one

            property string _running                    ///< name of the calibration
            property bool   _ended:         false
            property bool   _succeeded:     false
            property bool   _rebootNeeded:  false
            /// Lines of the vehicle, without the marks that are meant for the program
            readonly property string _said: panel.log.text.split("\n").map(line => line.replace(/^\[cal\] /, ""))
                                                          .filter(line => line !== "" && !line.startsWith("calibration started")).join("\n")

            /// How the last one ended. A cancelled one leaves neither a success nor a line
            readonly property string _outcome: !_ended ? "" : _said !== "" ? _said : _succeeded ? qsTr("Calibration complete") : ""

            /// A calibration counts with the mounting that the vehicle has, not with the one that waits
            function _ask(name, title, help, mounting, calibrate) {
                if (mounting && [_boardRotation].concat(_compasses.map(compass => compass.rotation)).some(fact => fact && _stage.contains(fact))) {
                    QGroundControl.showMessageDialog(sensorsPage, title, qsTr("The mounting was changed, but not written to the vehicle. Write or drop the changes first."))
                    return
                }
                askFactory.open({ title: title, help: help, mounting: mounting, start: () => {
                    _running = name
                    _ended = false
                    _succeeded = false
                    panel.log.text = ""
                    panel.helpText.text = ""
                    calibrate()
                } })
            }

            StagedFacts { id: stagedFacts; panel: controller }

            SensorsComponentController {
                id:                         controller
                statusLog:                  panel.log
                progressBar:                panel.progressBar
                orientationCalAreaHelpText: panel.helpText

                onResetStatusTextArea: panel.log.text = ""
                onMagCalComplete: {
                    page._rebootNeeded = true
                    compassResultFactory.open()
                }
                onWaitingForCancelChanged: {
                    if (controller.waitingForCancel) {
                        waitForCancelDialogFactory.open()
                    }
                }
                onCalibrationActiveChanged: {
                    if (controller.calibrationActive) {
                        globals.navigationBlockedReason = qsTr("Complete or cancel the current calibration first")
                    } else {
                        // The controller fills the bar after a success and empties it after anything else
                        page._succeeded = panel.progressBar.value === 1
                        page._ended = true
                        globals.navigationBlockedReason = ""
                    }
                }
            }
            Component.onDestruction: globals.navigationBlockedReason = ""

            // ---- Texts and rows of this page

            component Body: Text {
                Layout.fillWidth:       true
                Layout.preferredWidth:  1
                wrapMode:               Text.WordWrap
                color:                  Theme.textOnGlass
                font.family:            Theme.fontFamilyUi
                font.pixelSize:         Math.round(14.5 * sensorsPage._k)
            }
            /// Content of a dialog
            component Sheet: ColumnLayout {
                width:      Math.round(440 * sensorsPage._k)
                spacing:    Math.round(14 * sensorsPage._k)
            }
            component CalibrationRow: ColumnLayout {
                id: row
                property string name
                property string explanation
                /// What the vehicle knows about this calibration; empty when it does not tell
                property string status: needed ? qsTr("has to be calibrated") : qsTr("calibrated")
                property bool   needed: false
                property alias  button: button
                signal start()
                Layout.fillWidth:   true
                spacing:            0

                GridLayout {
                    Layout.fillWidth:       true
                    Layout.topMargin:       Math.round(9 * sensorsPage._k)
                    Layout.bottomMargin:    Layout.topMargin
                    columns:                row.width < 380 * sensorsPage._k ? 1 : 2
                    columnSpacing:          Math.round(16 * sensorsPage._k)
                    rowSpacing:             Math.round(8 * sensorsPage._k)

                    ColumnLayout {
                        Layout.fillWidth:       true
                        Layout.preferredWidth:  1   // the texts wrap; they must not widen the page
                        spacing:                Math.round(2 * sensorsPage._k)

                        Flow {
                            Layout.fillWidth:   true
                            spacing:            Math.round(10 * sensorsPage._k)
                            Text {
                                id:             nameText
                                text:           row.name
                                color:          Theme.textPrimary
                                font.family:    Theme.fontFamilyUi
                                font.pixelSize: Math.round(15 * sensorsPage._k)
                                font.weight:    Font.Medium
                            }
                            Text {
                                height:             nameText.height
                                verticalAlignment:  Text.AlignVCenter
                                visible:            text !== ""
                                text:               row.status
                                color:              row.needed ? Theme.warning : Theme.textOnGlassQuiet
                                font.family:        Theme.fontFamilyUi
                                font.pixelSize:     Math.round(13.5 * sensorsPage._k)
                                font.weight:        row.needed ? Font.DemiBold : Font.Normal
                            }
                        }
                        Body {
                            text:           row.explanation
                            color:          Theme.textOnGlassQuiet
                            font.pixelSize: Math.round(13 * sensorsPage._k)
                        }
                    }
                    SettingButton {
                        id:                 button
                        text:               qsTr("Calibrate")
                        Accessible.name:    row.name + ": " + text
                        onClicked:          row.start()
                    }
                }
                Rectangle {
                    Layout.fillWidth:       true
                    Layout.preferredHeight: 1
                    visible:                page.sectionIdFilter === ""
                    color:                  Theme.rowDivider
                }
            }

            ColumnLayout {
                id:         content
                width:      parent.width
                spacing:    0

                CalibrationPanel {
                    id:                         panel
                    Layout.fillWidth:           true
                    visible:                    controller.calibrationActive
                    heading:                    page._running
                    measured:                   true
                    nextButton.visible:         false
                    cancelButton.objectName:    "sensorsSetup_cancelCalibration"
                    cancelButton.enabled:       !controller.waitingForCancel
                    log.visible:                false
                    onCancel:                   controller.cancelCalibration()

                    // The positions say it all; without them the vehicle tells what to do
                    Body {
                        objectName: "calibrationSteps"
                        visible:    text !== "" && !controller.showOrientationCalArea
                        text:       page._said
                        textFormat: Text.PlainText
                        lineHeight: 1.25
                        color:      Theme.textPrimary
                    }
                }

                // ---- How the last calibration ended

                ColumnLayout {
                    Layout.fillWidth:       true
                    Layout.bottomMargin:    Math.round(14 * sensorsPage._k)
                    visible:                !controller.calibrationActive && (page._outcome !== "" || page._rebootNeeded)
                    spacing:                Math.round(8 * sensorsPage._k)

                    Body {
                        visible:        page._outcome !== ""
                        text:           page._running
                        color:          Theme.textPrimary
                        font.pixelSize: Math.round(17 * sensorsPage._k)
                        font.weight:    Font.DemiBold
                    }
                    Body {
                        objectName: "calibrationResult"
                        visible:    page._outcome !== ""
                        text:       page._outcome
                        textFormat: Text.PlainText
                        color:      page._succeeded ? Theme.textOnGlass : Theme.warning
                    }
                    Body {
                        visible:        page._rebootNeeded
                        text:           qsTr("Reboot the vehicle prior to flight.")
                        color:          Theme.warning
                        font.weight:    Font.DemiBold
                    }
                    SettingButton {
                        objectName: "calibrationReboot"
                        visible:    page._rebootNeeded
                        text:       qsTr("Reboot Vehicle")
                        onClicked:  controller.vehicle.rebootVehicle()
                    }
                }

                // ---- What can be calibrated

                CalibrationRow {
                    visible:            page._shows("Compass")
                    name:               qsTr("Compass")
                    explanation:        qsTr("The vehicle is turned around every axis, away from metal and wires")
                    needed:             page._raw("CAL_MAG0_ID", 0) === 0
                    button.objectName:  "sensorsSetup_calibrateCompass"
                    onStart: page._ask(name, qsTr("Calibrate Compass"),
                                 qsTr("For Compass calibration you will need to rotate your vehicle through a number of positions."),
                                 true, () => controller.calibrateCompass())
                }
                CalibrationRow {
                    visible:            page._shows("Gyroscope")
                    name:               qsTr("Gyroscope")
                    explanation:        qsTr("The vehicle stands still")
                    needed:             !page._gyroDone
                    button.objectName:  "sensorsSetup_calibrateGyro"
                    onStart: page._ask(name, qsTr("Calibrate Gyroscope"),
                                 qsTr("For Gyroscope calibration you will need to place your vehicle on a surface and leave it still."),
                                 false, () => controller.calibrateGyro())
                }
                CalibrationRow {
                    visible:            page._shows("Accelerometer")
                    name:               qsTr("Accelerometer")
                    explanation:        qsTr("Six positions, each one held still for a few seconds")
                    needed:             !page._accelDone
                    button.objectName:  "sensorsSetup_calibrateAccel"
                    onStart: page._ask(name, qsTr("Calibrate Accelerometer"),
                                 qsTr("For Accelerometer calibration you will need to place your vehicle on all six sides on a perfectly level surface and hold it still in each orientation for a few seconds."),
                                 true, () => controller.calibrateAccel())
                }
                CalibrationRow {
                    readonly property bool _possible: page._accelDone && page._gyroDone
                    visible:            page._shows("Level Horizon")
                    name:               qsTr("Level Horizon")
                    explanation:        _possible ? qsTr("The vehicle stands as it flies level") : qsTr("First the accelerometer and the gyroscope have to be calibrated")
                    // The vehicle does not tell whether it was done
                    status:             _possible ? qsTr("Now: roll %1°, pitch %2°").arg(page._raw("SENS_BOARD_X_OFF", 0).toFixed(1)).arg(page._raw("SENS_BOARD_Y_OFF", 0).toFixed(1)) : ""
                    button.objectName:  "sensorsSetup_level"
                    button.enabled:     _possible
                    onStart: page._ask(name, name,
                                 qsTr("To level the horizon you need to place the vehicle in its level flight position and leave still."),
                                 true, () => controller.calibrateLevel())
                }
                CalibrationRow {
                    visible:            page._shows("Airspeed")
                    name:               qsTr("Airspeed")
                    explanation:        qsTr("The sensor is sheltered from the wind, then you blow into it")
                    needed:             page._raw("SENS_DPRES_OFF", 0) === 0
                    button.objectName:  "sensorsSetup_airspeed"
                    onStart: page._ask(name, qsTr("Calibrate Airspeed"),
                                 qsTr("For Airspeed calibration you will need to keep your airspeed sensor out of any wind and then blow across the sensor. Do not touch the sensor or obstruct any holes during the calibration."),
                                 false, () => controller.calibrateAirspeed())
                }

                // ---- The positions: while it runs, and before, so that one knows what comes

                GridLayout {
                    id: poses
                    readonly property bool _preview: !controller.calibrationActive && ["Compass", "Accelerometer", "Gyroscope"].includes(page.sectionIdFilter)
                    /// Positions that are asked for, as the bits of CAL_MAG_SIDES
                    readonly property int _sides: page.sectionIdFilter === "Compass" ? page._raw("CAL_MAG_SIDES", 63) : page.sectionIdFilter === "Gyroscope" ? 32 : 63

                    Layout.fillWidth:   true
                    Layout.topMargin:   Math.round(14 * sensorsPage._k)
                    visible:            _preview || (controller.calibrationActive && controller.showOrientationCalArea)
                    columns:            page.width > 480 * sensorsPage._k ? 3 : 2
                    columnSpacing:      Math.round(10 * sensorsPage._k)
                    rowSpacing:         columnSpacing
                    uniformCellWidths:  true
                    uniformCellHeights: true

                    Repeater {
                        model: [
                            { side: "Down",         bit: 32,    name: qsTr("Level") },
                            { side: "Left",         bit: 4,     name: qsTr("On its left side") },
                            { side: "Right",        bit: 8,     name: qsTr("On its right side") },
                            { side: "NoseDown",     bit: 2,     name: qsTr("Nose down") },
                            { side: "TailDown",     bit: 1,     name: qsTr("Nose up") },
                            { side: "UpsideDown",   bit: 16,    name: qsTr("Upside down") }
                        ]
                        PoseCard {
                            id: pose
                            required property var modelData
                            readonly property bool _turning: controller.magCalInProgress && calState === PoseCard.CalState.InProgress
                            objectName:         `sensorsCal_${modelData.side[0].toLowerCase()}${modelData.side.slice(1)}Side`
                            Layout.fillWidth:   true
                            Layout.fillHeight:  true
                            visible:            poses._preview ? (poses._sides & modelData.bit) !== 0 : controller[`orientationCal${modelData.side}SideVisible`]
                            name:               modelData.name
                            calState:           controller[`orientationCal${modelData.side}SideState`]
                            calInProgressText:  controller.magCalInProgress ? qsTr("Rotate") : qsTr("Hold Still")
                            imageSource:        `qrc:///qmlimages/Vehicle${modelData.side}${_turning ? "Rotate" : ""}.png`
                        }
                    }
                }

                // ---- Mounting

                ParamSection {
                    Layout.fillWidth:   true
                    visible:            page._shows("Orientations")
                    heading:            qsTr("Mounting")

                    ParamChoice {
                        Layout.fillWidth:   true
                        objectName:         "boardRotation"
                        label:              qsTr("Autopilot Orientation")
                        description:        qsTr("If it is mounted in the direction of flight, select %1").arg(fact ? fact.enumStrings[fact.enumValues.findIndex(value => Number(value) === 0)] ?? "0" : "")
                        fact:               page._boardRotation
                    }
                    Repeater {
                        model: page._compasses.filter(compass => compass.external)
                        ParamChoice {
                            required property var modelData
                            Layout.fillWidth:   true
                            objectName:         "compassRotation" + modelData.index
                            label:              qsTr("Mag %1 Orientation").arg(modelData.index)
                            fact:               modelData.rotation
                        }
                    }
                    ParamNote {
                        visible:    page._compasses.some(compass => !compass.external)
                        text:       qsTr("An internal compass turns with the autopilot and has no orientation of its own")
                    }
                    ParamNote {
                        text:       qsTr("After a new orientation calibrate the sensors again")
                    }
                }
                ParamSection {
                    Layout.fillWidth:   true
                    visible:            page._shows("Orientations")
                    heading:            qsTr("Factory Reset")

                    Body {
                        text:   qsTr("Erases the calibration of the accelerometers, the gyroscopes and the compasses")
                        color:  Theme.textOnGlassQuiet
                    }
                    SettingButton {
                        objectName:         "sensorsSetup_factoryReset"
                        Layout.topMargin:   Math.round(8 * sensorsPage._k)
                        text:               qsTr("Erase calibration")
                        onClicked: QGroundControl.showMessageDialog(sensorsPage, text,
                                       qsTr("The calibration of the accelerometers, the gyroscopes and the compasses will be erased in the vehicle at once. It cannot fly until they are calibrated again."),
                                       Dialog.Cancel | Dialog.Ok, () => controller.resetFactoryParameters())
                    }
                }
            }

            // ---- Questions and answers

            QGCPopupDialogFactory { id: askFactory; dialogComponent: askComponent }
            Component {
                id: askComponent
                QGCPopupDialog {
                    property string help
                    property bool   mounting:   false
                    property var    start
                    buttons:    Dialog.Cancel | Dialog.Ok
                    onAccepted: start()

                    Sheet {
                        Body { text: help }
                        Body {
                            visible:        mounting && !QGroundControl.corePlugin.options.sensorsHaveFixedOrientation
                            text:           qsTr("Autopilot Orientation") + ": " + (page._boardRotation?.enumStringValue ?? "")
                            color:          Theme.textPrimary
                            font.weight:    Font.DemiBold
                        }
                        Body {
                            visible:    mounting && !QGroundControl.corePlugin.options.sensorsHaveFixedOrientation
                            text:       qsTr("Set autopilot orientation before calibrating.")
                        }
                        Body { text: qsTr("Click Ok to start calibration.") }
                    }
                }
            }

            QGCPopupDialogFactory { id: waitForCancelDialogFactory; dialogComponent: waitForCancelDialogComponent }
            Component {
                id: waitForCancelDialogComponent
                QGCSimpleMessageDialog {
                    title:      qsTr("Calibration Cancel")
                    text:       qsTr("Waiting for Vehicle to response to Cancel. This may take a few seconds.")
                    buttons:    0
                    Connections {
                        target: controller
                        function onWaitingForCancelChanged() {
                            if (!controller.waitingForCancel) {
                                close()
                            }
                        }
                    }
                }
            }

            QGCPopupDialogFactory { id: compassResultFactory; dialogComponent: compassResultComponent }
            Component {
                id: compassResultComponent
                QGCPopupDialog {
                    title:      qsTr("Compass Calibration Complete")
                    buttons:    Dialog.Ok
                    Sheet {
                        objectName: "postCompassCalibrationDialog"
                        Repeater {
                            model: page._compasses
                            Body {
                                required property var modelData
                                text: qsTr("Compass %1").arg(modelData.index) + ": " +
                                      (modelData.external ? qsTr("external") + ", " + modelData.rotation.enumStringValue : qsTr("internal"))
                            }
                        }
                        Body {
                            visible:    page._compasses.some(compass => compass.external) && !QGroundControl.corePlugin.options.sensorsHaveFixedOrientation
                            text:       qsTr("If an external compass points another way, correct it under Orientations")
                        }
                        Body {
                            text:           qsTr("Reboot the vehicle prior to flight.")
                            color:          Theme.warning
                            font.weight:    Font.DemiBold
                        }
                        SettingButton {
                            text:       qsTr("Reboot Vehicle")
                            onClicked: {
                                controller.vehicle.rebootVehicle()
                                close()
                            }
                        }
                    }
                }
            }
        }
    }
}
