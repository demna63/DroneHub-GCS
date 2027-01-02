import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls
import QGroundControl.AutoPilotPlugins.APM

import Custom

/// Calibration of the sensors, and how the autopilot and the compasses are mounted. A calibration writes into
/// the vehicle by itself; the mounting waits for "Write to vehicle" as on the other pages.
StagedSetupPage {
    id:             sensorsPage
    pageComponent:  sensorsPageComponent
    // ArduPilot reports itself armed during CompassMot, and an armed vehicle closes this page:
    // without the exception "Next", which ends the calibration, would close with it
    enabled:        !_disableDueToFlying && (!_disableDueToArmed || _calibrating)

    property bool           _calibrating:   false
    readonly property real  _k:             ScreenTools.defaultFontPixelHeight / 16

    Component {
        id: sensorsPageComponent

        Item {
            id:             page
            width:          sensorsPage.pageWidth
            height:         content.height + sensorsPage.bottomSpace

            readonly property string orientationHelpSet:    qsTr("If mounted in the direction of flight, select None.")
            readonly property string orientationHelpCal:    qsTr("Before calibrating make sure rotation settings are correct. ") + orientationHelpSet
            readonly property string compassHelp:           qsTr("For Compass calibration you will need to rotate your vehicle through a number of positions.")
            readonly property string accelHelp:             qsTr("For Accelerometer calibration you will need to place your vehicle on all six sides on a perfectly level surface and hold it still in each orientation for a few seconds.")

            readonly property var   _stage:             QGroundControl.corePlugin.stagedParameters
            readonly property var   _vehicle:           globals.activeVehicle
            property Fact           _boardRotation:     controller.getParameterFact(-1, "AHRS_ORIENTATION")
            property bool           _autoRotAvailable:  controller.parameterExists(-1, "COMPASS_AUTO_ROT")
            property Fact           _autoRotFact:       controller.getParameterFact(-1, "COMPASS_AUTO_ROT", false /* reportMissing */)
            property bool           _autoRot:           _autoRotAvailable ? _autoRotFact.rawValue == 2 : false
            property var            _gcsPosition:       QGroundControl.qgcPositionManger.gcsPosition
            property var            _mapPosition:       QGroundControl.flightMapPosition
            readonly property int   _compassCount:      sensorParams.rgCompassAvailable.filter(available => available).length

            // ---- The calibration that runs, or the last one

            property string _running                    ///< name of the calibration
            property bool   _canCancel:     false
            property bool   _hasNext:       false
            property bool   _measured:      false
            property bool   _succeeded:     false
            property bool   _compass:       false
            property bool   _rebootNeeded:  false
            /// Stays a moment after the end, so that nothing else comes under a finger that still taps "Next"
            readonly property bool _panelShown: controller.calibrationActive || lingering.running

            Timer { id: lingering; interval: 1200 }

            /// next: the user ends each step; cancel: the vehicle can be told to stop; measured: it reports how far it is
            function _start(name, next, cancel, measured, calibrate) {
                _running = name
                _hasNext = next
                _canCancel = cancel
                _measured = measured
                _compass = cancel
                _succeeded = false
                calibrate()
            }

            /// A calibration counts with the mounting that the vehicle has, not with the one that waits
            function _mountingWaits() {
                return [_boardRotation].concat(sensorParams.rgCompassRotFact, sensorParams.rgCompassUseFact, sensorParams.rgCompassPrio)
                                       .some(fact => _stage.contains(fact))
            }
            function _ask(title, factory, accelFirst) {
                if (accelFirst !== "" && controller.accelSetupNeeded) {
                    QGroundControl.showMessageDialog(sensorsPage, title, accelFirst)
                } else if (_mountingWaits()) {
                    QGroundControl.showMessageDialog(sensorsPage, title, qsTr("The mounting was changed, but not written to the vehicle. Write or drop the changes first."))
                } else {
                    factory()
                }
            }

            function sideCalState(done, inProgress) {
                return inProgress ? PoseCard.CalState.InProgress : done ? PoseCard.CalState.Completed : PoseCard.CalState.Incomplete
            }
            function _compassMask() {
                return sensorParams.rgCompassPrio.reduce((mask, fact, i) => mask | (fact.rawValue !== 0 ? 1 << i : 0), 0)
            }
            /// "external, primary"
            function _compassPlace(index) {
                const parts = []
                if (sensorParams.compassPrimaryFactAvailable) {
                    parts.push(sensorParams.rgCompassPrimary[index] ? qsTr("primary") : qsTr("secondary"))
                }
                if (sensorParams.rgCompassExternalParamAvailable[index]) {
                    parts.push(sensorParams.rgCompassExternal[index] ? qsTr("external") : qsTr("internal"))
                }
                return parts.join(", ")
            }

            APMSensorParams {
                id:                     sensorParams
                factPanelController:    controller
            }

            APMSensorsComponentController {
                id:                         controller
                statusLog:                  panel.log
                progressBar:                panel.progressBar
                nextButton:                 panel.nextButton
                cancelButton:               panel.cancelButton
                orientationCalAreaHelpText: panel.helpText

                property var rgCompassCalFitness: [ controller.compass1CalFitness, controller.compass2CalFitness, controller.compass3CalFitness ]

                onResetStatusTextArea: panel.log.text = ""
                onWaitingForCancelChanged: {
                    if (controller.waitingForCancel) {
                        waitForCancelDialogFactory.open()
                    }
                }
                onCalibrationComplete: (calType) => {
                    page._succeeded = true
                    switch (calType) {
                    case MAVLink.CalibrationMag:
                        page._rebootNeeded = true
                        compassResultFactory.open()
                        break
                    case MAVLink.CalibrationAccel:
                        page._rebootNeeded = true
                        accelResultFactory.open()
                        break
                    }
                }
                onCalibrationActiveChanged: {
                    sensorsPage._calibrating = controller.calibrationActive
                    if (controller.calibrationActive) {
                        // Sent before the first line of the new calibration
                        panel.log.text = ""
                        panel.helpText.text = ""
                        globals.navigationBlockedReason = qsTr("Complete or cancel the current calibration first")
                    } else {
                        lingering.restart()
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
                property string status
                property bool   needed:     false
                property bool   caution:    false
                property alias  button:     button
                signal start()
                Layout.fillWidth:   true
                spacing:            0

                Rectangle {
                    Layout.fillWidth:       true
                    Layout.preferredHeight: 1
                    color:                  Theme.rowDivider
                }
                GridLayout {
                    Layout.fillWidth:   true
                    Layout.topMargin:   Math.round(9 * sensorsPage._k)
                    Layout.bottomMargin: Layout.topMargin
                    columns:            row.width < 380 * sensorsPage._k ? 1 : 2
                    columnSpacing:      Math.round(16 * sensorsPage._k)
                    rowSpacing:         Math.round(8 * sensorsPage._k)

                    ColumnLayout {
                        Layout.fillWidth:       true
                        Layout.preferredWidth:  1   // the texts wrap; they must not widen the page
                        spacing:            Math.round(2 * sensorsPage._k)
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
                            color:          row.caution ? Theme.warning : Theme.textOnGlassQuiet
                            font.pixelSize: Math.round(13 * sensorsPage._k)
                        }
                    }
                    SettingButton {
                        id:                 button
                        property bool indicatorGreen: !row.needed
                        text:               qsTr("Calibrate")
                        Accessible.name:    row.name + ": " + text
                        onClicked:          row.start()
                    }
                }
            }

            ColumnLayout {
                id:         content
                width:      parent.width
                spacing:    0

                CalibrationPanel {
                    id:                     panel
                    Layout.fillWidth:       true
                    visible:                page._panelShown
                    heading:                page._running
                    measured:               page._measured
                    nextButton.visible:     page._hasNext
                    cancelButton.visible:   page._canCancel
                    onNext:                 controller.nextClicked()
                    onCancel:               controller.cancelCalibration()

                    GridLayout {
                        id:                 poses
                        Layout.fillWidth:   true
                        visible:            controller.showOrientationCalArea
                        columns:            page.width > 480 * sensorsPage._k ? 3 : 2
                        columnSpacing:      Math.round(10 * sensorsPage._k)
                        rowSpacing:         columnSpacing
                        uniformCellWidths:  true
                        uniformCellHeights: true

                        PoseCard {
                            objectName:         "sensorsCal_downSide"
                            Layout.fillWidth:   true
                            Layout.fillHeight:  true
                            visible:            controller.orientationCalDownSideVisible
                            name:               qsTr("Level")
                            calState:           sideCalState(controller.orientationCalDownSideDone, controller.orientationCalDownSideInProgress)
                            calInProgressText:  controller.orientationCalDownSideRotate ? qsTr("Rotate") : qsTr("Hold Still")
                            imageSource:        "qrc:///qmlimages/VehicleDown.png"
                        }
                        PoseCard {
                            objectName:         "sensorsCal_leftSide"
                            Layout.fillWidth:   true
                            Layout.fillHeight:  true
                            visible:            controller.orientationCalLeftSideVisible
                            name:               qsTr("On its left side")
                            calState:           sideCalState(controller.orientationCalLeftSideDone, controller.orientationCalLeftSideInProgress)
                            calInProgressText:  controller.orientationCalLeftSideRotate ? qsTr("Rotate") : qsTr("Hold Still")
                            imageSource:        "qrc:///qmlimages/VehicleLeft.png"
                        }
                        PoseCard {
                            objectName:         "sensorsCal_rightSide"
                            Layout.fillWidth:   true
                            Layout.fillHeight:  true
                            visible:            controller.orientationCalRightSideVisible
                            name:               qsTr("On its right side")
                            calState:           sideCalState(controller.orientationCalRightSideDone, controller.orientationCalRightSideInProgress)
                            calInProgressText:  controller.orientationCalRightSideRotate ? qsTr("Rotate") : qsTr("Hold Still")
                            imageSource:        "qrc:///qmlimages/VehicleRight.png"
                        }
                        PoseCard {
                            objectName:         "sensorsCal_noseDownSide"
                            Layout.fillWidth:   true
                            Layout.fillHeight:  true
                            visible:            controller.orientationCalNoseDownSideVisible
                            name:               qsTr("Nose down")
                            calState:           sideCalState(controller.orientationCalNoseDownSideDone, controller.orientationCalNoseDownSideInProgress)
                            calInProgressText:  controller.orientationCalNoseDownSideRotate ? qsTr("Rotate") : qsTr("Hold Still")
                            imageSource:        "qrc:///qmlimages/VehicleNoseDown.png"
                        }
                        PoseCard {
                            objectName:         "sensorsCal_tailDownSide"
                            Layout.fillWidth:   true
                            Layout.fillHeight:  true
                            visible:            controller.orientationCalTailDownSideVisible
                            name:               qsTr("Nose up")
                            calState:           sideCalState(controller.orientationCalTailDownSideDone, controller.orientationCalTailDownSideInProgress)
                            calInProgressText:  controller.orientationCalTailDownSideRotate ? qsTr("Rotate") : qsTr("Hold Still")
                            imageSource:        "qrc:///qmlimages/VehicleTailDown.png"
                        }
                        PoseCard {
                            objectName:         "sensorsCal_upsideDownSide"
                            Layout.fillWidth:   true
                            Layout.fillHeight:  true
                            visible:            controller.orientationCalUpsideDownSideVisible
                            name:               qsTr("Upside down")
                            calState:           sideCalState(controller.orientationCalUpsideDownSideDone, controller.orientationCalUpsideDownSideInProgress)
                            calInProgressText:  controller.orientationCalUpsideDownSideRotate ? qsTr("Rotate") : qsTr("Hold Still")
                            imageSource:        "qrc:///qmlimages/VehicleUpsideDown.png"
                        }
                    }
                }

                // ---- How the last calibration ended

                ColumnLayout {
                    Layout.fillWidth:       true
                    Layout.bottomMargin:    Math.round(14 * sensorsPage._k)
                    visible:                !page._panelShown && (resultLog.text !== "" || page._rebootNeeded)
                    spacing:                Math.round(8 * sensorsPage._k)

                    Body {
                        visible:        resultLog.visible
                        text:           page._running
                        color:          Theme.textPrimary
                        font.pixelSize: Math.round(17 * sensorsPage._k)
                        font.weight:    Font.DemiBold
                    }
                    Body {
                        id:             resultLog
                        objectName:     "calibrationResult"
                        visible:        text !== ""
                        text:           panel.log.text
                        textFormat:     Text.PlainText
                        color:          page._succeeded ? Theme.textOnGlass : Theme.warning
                    }
                    Body {
                        visible:        page._rebootNeeded
                        text:           qsTr("YOU MUST REBOOT YOUR VEHICLE AFTER EACH CALIBRATION.")
                        color:          Theme.warning
                        font.weight:    Font.DemiBold
                    }
                    SettingButton {
                        objectName: "calibrationReboot"
                        visible:    page._rebootNeeded || (page._compass && !page._succeeded)
                        text:       qsTr("Reboot Vehicle")
                        onClicked:  controller.vehicle.rebootVehicle()
                    }
                }

                // ---- What can be calibrated

                ColumnLayout {
                    Layout.fillWidth:   true
                    visible:            !page._panelShown
                    spacing:            0

                    CalibrationRow {
                        name:               qsTr("Accelerometer")
                        explanation:        qsTr("Six positions, each one held still for a few seconds")
                        needed:             controller.accelSetupNeeded
                        status:             needed ? qsTr("has to be calibrated") : qsTr("calibrated")
                        button.objectName:  "sensorsSetup_calibrateAccel"
                        onStart:            page._ask(qsTr("Calibrate Accelerometer"), () => accelDialogFactory.open(), "")
                    }
                    CalibrationRow {
                        name:               qsTr("Compass")
                        explanation:        qsTr("The vehicle is turned around every axis, away from metal and wires")
                        needed:             controller.compassSetupNeeded
                        status:             needed ? qsTr("has to be calibrated") : qsTr("calibrated")
                        button.objectName:  "sensorsSetup_calibrateCompass"
                        onStart:            page._ask(qsTr("Calibrate Compass"), () => compassDialogFactory.open(), qsTr("Accelerometer must be calibrated prior to Compass."))
                    }
                    CalibrationRow {
                        name:               qsTr("Level Horizon")
                        explanation:        qsTr("The vehicle stands as it flies level")
                        button.objectName:  "sensorsSetup_level"
                        onStart: page._ask(name, () => QGroundControl.showMessageDialog(sensorsPage, name,
                                     qsTr("To level the horizon you need to place the vehicle in its level flight position and press Ok."),
                                     Dialog.Cancel | Dialog.Ok,
                                     () => page._start(name, false, false, false, () => controller.levelHorizon())),
                                 qsTr("Accelerometer must be calibrated prior to Level Horizon."))
                    }
                    CalibrationRow {
                        name:               qsTr("Gyro")
                        explanation:        qsTr("The vehicle stands still")
                        visible:            !!page._vehicle && (page._vehicle.multiRotor || page._vehicle.rover || page._vehicle.sub)
                        button.objectName:  "sensorsSetup_gyro"
                        onStart: QGroundControl.showMessageDialog(sensorsPage, qsTr("Calibrate Gyro"),
                                     qsTr("For Gyroscope calibration you will need to place your vehicle on a surface and leave it still.\n\nClick Ok to start calibration."),
                                     Dialog.Cancel | Dialog.Ok,
                                     () => page._start(name, false, false, false, () => controller.calibrateGyro()))
                    }
                    CalibrationRow {
                        readonly property bool   _plane:    !!page._vehicle && page._vehicle.fixedWing
                        readonly property string _altText:  page._vehicle && page._vehicle.sub ? qsTr("depth") : qsTr("altitude")
                        readonly property string _airspeed: _plane ? qsTr("To calibrate the airspeed sensor shield it from the wind. Do not touch the sensor or obstruct any holes during the calibration.") : ""
                        name:               _plane ? qsTr("Baro/Airspeed") : qsTr("Pressure")
                        explanation:        qsTr("The %1 becomes zero here").arg(_altText)
                        button.objectName:  "sensorsSetup_pressure"
                        onStart: QGroundControl.showMessageDialog(sensorsPage, name,
                                     qsTr("Pressure calibration will set the %1 to zero at the current pressure reading. %2").arg(_altText).arg(_airspeed),
                                     Dialog.Cancel | Dialog.Ok,
                                     () => page._start(name, false, false, false, () => controller.calibratePressure()))
                    }
                    CalibrationRow {
                        name:               qsTr("CompassMot")
                        explanation:        qsTr("How much the motors disturb the compass. The propellers will spin!")
                        caution:            true
                        visible:            !!page._vehicle && page._vehicle.supports.motorInterference
                        button.objectName:  "sensorsSetup_compassMot"
                        onStart:            compassMotDialogFactory.open()
                    }
                }

                // ---- Mounting

                ParamSection {
                    Layout.fillWidth:   true
                    visible:            !page._panelShown
                    heading:            qsTr("Mounting")

                    ParamChoice {
                        Layout.fillWidth:   true
                        objectName:         "boardRotation"
                        label:              qsTr("Autopilot rotation")
                        description:        orientationHelpSet
                        fact:               page._boardRotation
                    }
                }

                Repeater {
                    model: 3

                    ParamSection {
                        id: compass
                        required property int index
                        readonly property var _use:         sensorParams.rgCompassUseParamAvailable[index] ? sensorParams.rgCompassUseFact[index] : null
                        readonly property bool _used:       { void(page._stage.revision); return !_use || (void(_use.value), Number(page._stage.value(_use)) !== 0) }
                        /// Place in the order of use: staged, and what the vehicle has. -1: none
                        readonly property int _priority:    { void(page._stage.revision); return _slot(fact => page._stage.rawValue(fact)) }
                        readonly property int _priorityNow: { void(page._stage.revision); return _slot(fact => page._stage.vehicleValue(fact)) }
                        function _slot(read) {
                            const id = Number(sensorParams.rgCompassId[index].rawValue)
                            return sensorParams.compassPrioFactsAvailable ? sensorParams.rgCompassPrio.findIndex(fact => (void(fact.rawValue), Number(read(fact)) === id)) : -1
                        }
                        /// The compass that stands at \a slot goes where this one was, or to a free place: none drops out of the order
                        function _take(slot) {
                            const places = sensorParams.rgCompassPrio.slice(0, page._compassCount)
                            const before = _priority >= 0 ? _priority : places.findIndex((fact, i) => i !== slot && Number(page._stage.rawValue(fact)) === 0)
                            const other = page._stage.rawValue(places[slot])
                            if (before === slot) {
                                return
                            }
                            page._stage.setRaw(places[slot], sensorParams.rgCompassId[index].rawValue)
                            if (before >= 0) {
                                page._stage.setRaw(sensorParams.rgCompassPrio[before], other)
                            }
                        }

                        Layout.fillWidth:   true
                        visible:            !page._panelShown && sensorParams.rgCompassAvailable[index]
                        heading:            qsTr("Compass %1").arg(index + 1)

                        // Only for its decode(): a label of QGC keeps a font size of its own
                        APMSensorIdDecoder { id: chip; visible: false; fact: sensorParams.rgCompassId[compass.index] }
                        Body {
                            Layout.bottomMargin:    Math.round(4 * sensorsPage._k)
                            text:                   [chip.text, page._compassPlace(compass.index)].filter(part => part !== "").join("   ")
                            color:                  Theme.textOnGlassQuiet
                            font.pixelSize:         Math.round(13.5 * sensorsPage._k)
                        }
                        ParamSwitch {
                            Layout.fillWidth:   true
                            objectName:         "compassUse" + compass.index
                            label:              qsTr("Use Compass")
                            fact:               compass._use
                            visible:            compass._use !== null && !sensorParams.rgCompassPrimary[compass.index]
                        }
                        ParamRow {
                            Layout.fillWidth:   true
                            label:              qsTr("Priority")
                            description:        compass._priority < 0 ? qsTr("Not set: the vehicle does not count with this compass") : ""
                            caution:            true
                            secondary:          true
                            fact:               compass._use
                            visible:            sensorParams.compassPrioFactsAvailable && compass._use !== null && compass._used
                            SegmentSwitch {
                                objectName: "compassPriority" + compass.index
                                enabled:    !page._stage.writing
                                options:    Array.from({ length: page._compassCount }, (_, i) => String(i + 1))
                                current:    compass._priority
                                onChosen:   (slot) => compass._take(slot)
                                StagedEdge {
                                    radius:     parent.radius
                                    visible:    compass._priority !== compass._priorityNow
                                }
                            }
                        }
                        ParamChoice {
                            Layout.fillWidth:   true
                            objectName:         "compassRotation" + compass.index
                            label:              qsTr("Orientation")
                            description:        qsTr("If the compass or GPS module is mounted in flight direction, leave the default value (None)")
                            fact:               sensorParams.rgCompassRotParamAvailable[compass.index] ? sensorParams.rgCompassRotFact[compass.index] : null
                            visible:            fact !== null && !page._autoRot && sensorParams.rgCompassExternal[compass.index]
                        }
                    }
                }

                ParamSection {
                    id: declination
                    readonly property var _auto: page._vehicle && page._vehicle.sub ? controller.getParameterFact(-1, "COMPASS_AUTODEC", false /* reportMissing */) : null
                    Layout.fillWidth:   true
                    visible:            !page._panelShown && !!page._vehicle && page._vehicle.sub
                    heading:            qsTr("Magnetic Declination")

                    ParamSwitch {
                        id:                 manualDeclination
                        Layout.fillWidth:   true
                        label:              qsTr("Manual Magnetic Declination")
                        fact:               declination._auto
                        custom:             true
                        checked:            value !== undefined && Number(value) === 0
                        onToggled:          (wanted) => error = stage.set(fact, wanted ? 0 : 1)
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        visible:            manualDeclination.checked
                        label:              qsTr("Magnetic Declination")
                        fact:               sensorParams.declinationFact
                    }
                }
            }

            // ---- Questions before a calibration

            QGCPopupDialogFactory { id: accelDialogFactory; dialogComponent: accelDialogComponent }
            Component {
                id: accelDialogComponent

                QGCPopupDialog {
                    title:      qsTr("Calibrate Accelerometer")
                    buttons:    Dialog.Ok | Dialog.Cancel
                    onAccepted: page._start(qsTr("Accelerometer"), !simple.on, false, !simple.on, () => controller.calibrateAccel(simple.on))

                    Sheet {
                        Body { text: simple.on ? qsTr("The vehicle stands level and still.") : page.accelHelp }
                        Body { text: page.orientationHelpCal }
                        Body {
                            text:           qsTr("Autopilot rotation") + ": " + page._boardRotation.enumStringValue
                            color:          Theme.textPrimary
                            font.weight:    Font.DemiBold
                        }
                        RowLayout {
                            Layout.fillWidth:   true
                            spacing:            Math.round(12 * sensorsPage._k)
                            Body {
                                text:   qsTr("Simple calibration")
                                color:  Theme.textPrimary
                            }
                            ToggleButton {
                                id:                 simple
                                objectName:         "simpleAccel"
                                Accessible.name:    qsTr("Simple calibration")
                                onClicked:          on = !on
                            }
                        }
                        Body {
                            text:   qsTr("Simple accelerometer calibration is less precise but allows calibrating without rotating the vehicle. Check this if you have a large/heavy vehicle.")
                            color:  Theme.textOnGlassQuiet
                        }
                    }
                }
            }

            QGCPopupDialogFactory { id: compassDialogFactory; dialogComponent: compassDialogComponent }
            Component {
                id: compassDialogComponent

                QGCPopupDialog {
                    id:         compassDialog
                    title:      qsTr("Calibrate Compass")
                    buttons:    Dialog.Ok | Dialog.Cancel

                    readonly property bool _noPosition: fast.on && !page._vehicle.coordinate.isValid
                    readonly property bool _typed:      fast.on && !fromGcs.on && !fromMap.on

                    onAccepted: {
                        if (!fast.on) {
                            page._start(qsTr("Compass"), false, true, true, () => controller.calibrateCompass())
                            return
                        }
                        let lat = parseFloat(latitude.text)
                        let lon = parseFloat(longitude.text)
                        if (fromMap.on) {
                            lat = page._mapPosition.latitude
                            lon = page._mapPosition.longitude
                        }
                        if (fromGcs.on) {
                            lat = page._gcsPosition.latitude
                            lon = page._gcsPosition.longitude
                        }
                        if (!isNaN(lat) && !isNaN(lon)) {
                            page._start(qsTr("Compass"), false, true, false, () => controller.calibrateCompassNorth(lat, lon, page._compassMask()))
                        }
                    }

                    component Choice: RowLayout {
                        property alias on:      choiceSwitch.on
                        property alias text:    choiceText.text
                        Layout.fillWidth:   true
                        spacing:            Math.round(12 * sensorsPage._k)
                        Body { id: choiceText; color: Theme.textPrimary }
                        ToggleButton {
                            id:                 choiceSwitch
                            Accessible.name:    choiceText.text
                            onClicked:          on = !on
                        }
                    }

                    Sheet {
                        Body { text: page.compassHelp }
                        Body { text: page.orientationHelpCal }
                        Body {
                            text:           qsTr("Autopilot rotation") + ": " + page._boardRotation.enumStringValue
                            color:          Theme.textPrimary
                            font.weight:    Font.DemiBold
                        }
                        Choice { id: fast; text: qsTr("Fast Calibration") }
                        Body {
                            text:   qsTr("Fast compass calibration given vehicle position and yaw. This ") +
                                    qsTr("results in zero diagonal and off-diagonal elements, so is only ") +
                                    qsTr("suitable for vehicles where the field is close to spherical. It is ") +
                                    qsTr("useful for large vehicles where moving the vehicle to calibrate it ") +
                                    qsTr("is difficult. Point the vehicle North before using it.")
                            color:  Theme.textOnGlassQuiet
                        }
                        Body {
                            visible:    compassDialog._noPosition
                            text:       qsTr("Vehicle has no Valid positon, please provide it")
                            color:      Theme.warning
                        }
                        Choice {
                            id:         fromGcs
                            visible:    compassDialog._noPosition && page._gcsPosition.isValid
                            on:         page._gcsPosition.isValid
                            text:       qsTr("Use GCS position instead")
                        }
                        Choice {
                            id:         fromMap
                            visible:    compassDialog._noPosition && !page._gcsPosition.isValid
                            text:       qsTr("Use current map position instead")
                        }
                        Body {
                            visible:    fromMap.on
                            text:       page._mapPosition.latitude.toFixed(4) + ", " + page._mapPosition.longitude.toFixed(4)
                        }
                        RowLayout {
                            visible:    compassDialog._typed
                            spacing:    Math.round(10 * sensorsPage._k)
                            ParamNumberInput { id: latitude; text: "0.00"; accept: (typed) => !isNaN(parseFloat(typed)); Accessible.name: qsTr("Latitude") }
                            ParamNumberInput { id: longitude; text: "0.00"; accept: (typed) => !isNaN(parseFloat(typed)); Accessible.name: qsTr("Longitude") }
                        }
                    }
                }
            }

            QGCPopupDialogFactory { id: compassMotDialogFactory; dialogComponent: compassMotDialogComponent }
            Component {
                id: compassMotDialogComponent

                QGCPopupDialog {
                    title:      qsTr("Compass Motor Interference Calibration")
                    buttons:    Dialog.Cancel | Dialog.Ok
                    onAccepted: page._start(qsTr("CompassMot"), true, false, false, () => controller.calibrateMotorInterference())

                    Sheet {
                        Body {
                            text:           qsTr("How much the motors disturb the compass. The propellers will spin!")
                            color:          Theme.warning
                            font.weight:    Font.DemiBold
                        }
                        StepList {
                            Layout.fillWidth: true
                            steps: [
                                qsTr("Disconnect your props, flip them over and rotate them one position around the frame. ") +
                                qsTr("In this configuration they should push the copter down into the ground when the throttle is raised."),
                                qsTr("Secure the copter (perhaps with tape) so that it does not move."),
                                qsTr("Turn on your transmitter and keep throttle at zero."),
                                qsTr("Click Ok to start CompassMot calibration.")
                            ]
                        }
                        Body {
                            text:   qsTr("This is recommended for vehicles that have only an internal compass and on vehicles where there is significant interference on the compass from the motors, power wires, etc. ") +
                                    qsTr("CompassMot only works well if you have a battery current monitor because the magnetic interference is linear with current drawn. ") +
                                    qsTr("It is technically possible to set-up CompassMot using throttle but this is not recommended.")
                            color:  Theme.textOnGlassQuiet
                        }
                    }
                }
            }

            // ---- While it is cancelled, and the results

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
                    id:         compassResultDialog
                    title:      qsTr("Calibration complete")
                    buttons:    Dialog.Ok

                    Sheet {
                        objectName: "postOnboardCompassCalibrationDialog"

                        Repeater {
                            model: 3
                            ColumnLayout {
                                id: result
                                required property int index
                                readonly property real _fitness:    controller.rgCompassCalFitness[index]
                                // An internal compass sits among the electronics: twice the error is normal
                                readonly property real _factor:     sensorParams.rgCompassExternal[index] ? 1 : 2
                                readonly property real _good:       8 * _factor
                                readonly property real _poor:       15 * _factor
                                readonly property real _range:      25 * _factor
                                Layout.fillWidth:   true
                                visible:            sensorParams.rgCompassAvailable[index] && sensorParams.rgCompassUseFact[index].value
                                spacing:            Math.round(6 * sensorsPage._k)

                                Body {
                                    text:           qsTr("Compass %1").arg(result.index + 1)
                                    color:          Theme.textPrimary
                                    font.weight:    Font.DemiBold
                                }
                                Item {
                                    Layout.fillWidth:       true
                                    Layout.preferredHeight: Math.round(14 * sensorsPage._k)
                                    Row {
                                        anchors.verticalCenter: parent.verticalCenter
                                        width:                  parent.width
                                        Repeater {
                                            model: [{ size: result._good, color: Theme.scaleFillStrong },
                                                    { size: result._poor - result._good, color: Theme.warning },
                                                    { size: result._range - result._poor, color: Theme.danger }]
                                            Rectangle {
                                                required property var modelData
                                                width:  parent.width * modelData.size / result._range
                                                height: Math.round(6 * sensorsPage._k)
                                                color:  modelData.color
                                            }
                                        }
                                    }
                                    Rectangle {
                                        x:              (parent.width - width) * Math.min(Math.max(result._fitness, 0), result._range) / result._range
                                        width:          parent.height
                                        height:         width
                                        radius:         width / 2
                                        color:          Theme.textPrimary
                                        border.width:   Math.round(3 * sensorsPage._k)
                                        border.color:   Theme.knobFill
                                    }
                                }
                                Body {
                                    text:   result._fitness <= result._good ? qsTr("Good")
                                          : result._fitness <= result._poor ? qsTr("Questionable. Check the compass position within your vehicle and re-do the calibration.")
                                          : qsTr("This compass should not be used.")
                                    color:  result._fitness <= result._good ? Theme.textOnGlass : result._fitness <= result._poor ? Theme.warning : Theme.danger
                                }
                            }
                        }
                        Body {
                            text:           qsTr("YOU MUST REBOOT YOUR VEHICLE AFTER EACH CALIBRATION.")
                            color:          Theme.warning
                            font.weight:    Font.DemiBold
                        }
                        SettingButton {
                            text: qsTr("Reboot Vehicle")
                            onClicked: {
                                controller.vehicle.rebootVehicle()
                                compassResultDialog.close()
                            }
                        }
                    }
                }
            }

            QGCPopupDialogFactory { id: accelResultFactory; dialogComponent: accelResultComponent }
            Component {
                id: accelResultComponent

                QGCPopupDialog {
                    id:     accelResultDialog
                    title:  qsTr("Calibration complete")

                    Sheet {
                        objectName: "postCalibrationDialog"
                        Body {
                            text:           qsTr("YOU MUST REBOOT YOUR VEHICLE AFTER EACH CALIBRATION.")
                            color:          Theme.warning
                            font.weight:    Font.DemiBold
                        }
                        SettingButton {
                            text: qsTr("Reboot Vehicle")
                            onClicked: {
                                controller.vehicle.rebootVehicle()
                                accelResultDialog.close()
                            }
                        }
                    }
                }
            }
        }
    }
}
