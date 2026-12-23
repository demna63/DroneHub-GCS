/****************************************************************************
 * DroneHub GCS — flight-mode indicator with Georgian display labels.
 *
 * Override of the stock src/QmlControls/FlightModeIndicator.qml. PX4 v1.14+ sends
 * flight-mode names dynamically over MAVLink (Safe Recovery, Position Slow, …),
 * bypassing QGC's static tr() catalog, so the menu showed English. We map mode
 * names to Georgian for DISPLAY only: the current-mode label and each menu button
 * show _modeLabel(name), while selection, visibility and the edit-mode hide/show
 * logic all use the ORIGINAL name (modelData / modeRepeater.model[i]) — so the
 * value sent to the vehicle and the persisted hidden-modes list are never altered.
 * Only the label (50), the button text (modeButton) and the edit-mode match
 * (button.modeName) differ from upstream.
 ****************************************************************************/

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls
import QGroundControl.FactControls

Item {
    id:                     control
    Layout.preferredWidth:  mainLayout.width
    // DroneHub: FlyViewToolBarIndicators lays chips out in a plain Row/Loader (not a
    // RowLayout), where Layout.* is ignored — without an explicit width the chip
    // collapsed to 0 and the flight mode never showed in the toolbar.
    width:                  mainLayout.width

    property bool   showIndicator:          true
    property bool   waitForParameters:      false

    property real fontPointSize:    ScreenTools.largeFontPointSize
    property var  activeVehicle:    QGroundControl.multiVehicleManager.activeVehicle
    property bool allowEditMode:    true
    property bool editMode:         false
    /// Mode name colour; the toolbar pill passes the accent
    property color accentColor:     qgcPal.text

    // DroneHub: display-only flight-mode labels go through the translator (ts context
    // "FlightModeName"), so they follow the app language: an English UI shows the
    // firmware's own names, a Georgian UI shows qgc_ka.ts translations. The set/edit
    // logic always uses the ORIGINAL name. A name shared by PX4 and ArduPilot (e.g.
    // "Land") means the same on both, so one translation serves both firmwares.
    // Unknown names fall through unchanged. The list below only registers the PX4
    // names (static + v1.14+ dynamic) for lupdate; it is not read at runtime.
    readonly property var _translatableModeNames: [
        QT_TRANSLATE_NOOP("FlightModeName", "Manual"),
        QT_TRANSLATE_NOOP("FlightModeName", "Stabilized"),
        QT_TRANSLATE_NOOP("FlightModeName", "Acro"),
        QT_TRANSLATE_NOOP("FlightModeName", "Rattitude"),
        QT_TRANSLATE_NOOP("FlightModeName", "Altitude"),
        QT_TRANSLATE_NOOP("FlightModeName", "Altitude Cruise"),
        QT_TRANSLATE_NOOP("FlightModeName", "Position"),
        QT_TRANSLATE_NOOP("FlightModeName", "Position Slow"),
        QT_TRANSLATE_NOOP("FlightModeName", "Offboard"),
        QT_TRANSLATE_NOOP("FlightModeName", "Ready"),
        QT_TRANSLATE_NOOP("FlightModeName", "Takeoff"),
        QT_TRANSLATE_NOOP("FlightModeName", "VTOL Takeoff"),
        QT_TRANSLATE_NOOP("FlightModeName", "Hold"),
        QT_TRANSLATE_NOOP("FlightModeName", "Mission"),
        QT_TRANSLATE_NOOP("FlightModeName", "Return"),
        QT_TRANSLATE_NOOP("FlightModeName", "Return to Groundstation"),
        QT_TRANSLATE_NOOP("FlightModeName", "Land"),
        QT_TRANSLATE_NOOP("FlightModeName", "Precision Land"),
        QT_TRANSLATE_NOOP("FlightModeName", "Precision Landing"),
        QT_TRANSLATE_NOOP("FlightModeName", "Follow Me"),
        QT_TRANSLATE_NOOP("FlightModeName", "Follow Target"),
        QT_TRANSLATE_NOOP("FlightModeName", "Orbit"),
        QT_TRANSLATE_NOOP("FlightModeName", "Simple"),
        QT_TRANSLATE_NOOP("FlightModeName", "Safe Recovery"),
        QT_TRANSLATE_NOOP("FlightModeName", "Guided Course"),
        QT_TRANSLATE_NOOP("FlightModeName", "Unknown")
    ]

    function _modeLabel(m) {
        return (m === undefined || m === "") ? m : qsTranslate("FlightModeName", m)
    }
    property bool _isVTOL:          activeVehicle ? activeVehicle.vtol : false
    property bool _vtolInFWDFlight: activeVehicle ? activeVehicle.vtolInFwdFlight : false
    property var  _vehicleInAir:    activeVehicle ? activeVehicle.flying || activeVehicle.landing : false

    QGCPalette { id: qgcPal }

    RowLayout {
        id:                     mainLayout
        anchors.verticalCenter: parent.verticalCenter
        spacing:                ScreenTools.defaultFontPixelWidth / 2

        QGCColoredImage {
            id:                     flightModeIcon
            Layout.preferredWidth:  ScreenTools.defaultFontPixelWidth * 3
            Layout.preferredHeight: ScreenTools.defaultFontPixelHeight
            fillMode:               Image.PreserveAspectFit
            mipmap:                 true
            color:                  qgcPal.text
            source:                 "/qmlimages/FlightModesComponentIcon.png"
        }

        QGCLabel {
            id:                 flightModeLabel
            text:               activeVehicle ? control._modeLabel(activeVehicle.flightMode) : qsTr("N/A", "No data to display")
            color:              control.accentColor
            font.pointSize:     fontPointSize
            font.weight:        Font.DemiBold

        }

        QGCLabel {
            id:                     vtolModeLabel
            Layout.alignment:       Qt.AlignVCenter
            horizontalAlignment:    Text.AlignHCenter
            text:                   _vtolInFWDFlight ? qsTr("FW\nVTOL") : qsTr("MR\nVTOL")
            font.pointSize:         ScreenTools.smallFontPointSize
            wrapMode:               Text.WordWrap
            visible:                _isVTOL
        }
    }

    MouseArea {
        anchors.fill:   mainLayout
        onClicked:      mainWindow.showIndicatorDrawer(drawerComponent, control)
    }

    Component {
        id: drawerComponent

        ToolIndicatorPage {
            showExpand:         true
            waitForParameters:                  false
            expandedComponentWaitForParameters: true

            contentComponent:    flightModeContentComponent
            expandedComponent:   flightModeExpandedComponent

            onExpandedChanged: {
                if (!expanded) {
                    editMode = false
                }
            }
        }
    }

    Component {
        id: flightModeContentComponent

        ColumnLayout {
            id:         modeColumn
            spacing:    ScreenTools.defaultFontPixelWidth / 2

            property var    activeVehicle:            QGroundControl.multiVehicleManager.activeVehicle
            property var    flightModeSettings:       QGroundControl.settingsManager.flightModeSettings
            property var    hiddenFlightModesFact:    null
            property var    hiddenFlightModesList:    []

            Component.onCompleted: {
                // Hidden flight modes are classified by firmware and vehicle class
                var hiddenFlightModesPropPrefix
                if (activeVehicle.px4Firmware) {
                    hiddenFlightModesPropPrefix = "px4HiddenFlightModes"
                } else if (activeVehicle.apmFirmware) {
                    hiddenFlightModesPropPrefix = "apmHiddenFlightModes"
                } else {
                    control.allowEditMode = false
                }
                if (control.allowEditMode) {
                    var hiddenFlightModesProp = hiddenFlightModesPropPrefix + activeVehicle.vehicleClassInternalName()
                    if (flightModeSettings.hasOwnProperty(hiddenFlightModesProp)) {
                        hiddenFlightModesFact = flightModeSettings[hiddenFlightModesProp]
                        // Split string into list of flight modes
                        if (hiddenFlightModesFact && hiddenFlightModesFact.value !== "") {
                            hiddenFlightModesList = hiddenFlightModesFact.value.split(",")
                        }
                    } else {
                        control.allowEditMode = false
                    }
                }
                hiddenModesLabel.calcVisible()
            }

            Connections {
                target: control
                function onEditModeChanged() {
                    if (editMode) {
                        for (var i=0; i<modeRepeater.count; i++) {
                            var button      = modeRepeater.itemAt(i).children[0]
                            var checkBox    = modeRepeater.itemAt(i).children[1]

                            // Match against the ORIGINAL mode name, not the localized button text.
                            checkBox.checked = !hiddenFlightModesList.find(item => { return item === button.modeName } )
                        }
                    }
                }
            }

            QGCDelayButton {
                id:                 vtolTransitionButton
                Layout.fillWidth:   true
                text:               _vtolInFWDFlight ? qsTr("Transition to Multi-Rotor") : qsTr("Transition to Fixed Wing")
                visible:            _isVTOL && _vehicleInAir

                onActivated: {
                    _activeVehicle.vtolInFwdFlight = !_vtolInFWDFlight
                    mainWindow.closeIndicatorDrawer()
                }
            }

            Repeater {
                id:     modeRepeater
                model:  activeVehicle ? activeVehicle.flightModes : []

                RowLayout {
                    spacing: ScreenTools.defaultFontPixelWidth
                    visible: editMode || !hiddenFlightModesList.find(item => { return item === modelData } )

                    QGCDelayButton {
                        id:                 modeButton
                        property string     modeName: modelData          // original name, for set + edit-mode match
                        text:               control._modeLabel(modelData) // localized display only
                        delay:              flightModeSettings.requireModeChangeConfirmation.rawValue ? defaultDelay : 0
                        Layout.fillWidth:   true

                        onActivated: {
                            if (editMode) {
                                parent.children[1].toggle()
                                parent.children[1].clicked()
                            } else {
                                //var controller = globals.guidedControllerFlyView
                                //controller.confirmAction(controller.actionSetFlightMode, modelData)
                                activeVehicle.flightMode = modelData
                                mainWindow.closeIndicatorDrawer()
                            }
                        }
                    }

                    QGCCheckBoxSlider {
                        visible: editMode

                        onClicked: {
                            hiddenFlightModesList = []
                            for (var i=0; i<modeRepeater.count; i++) {
                                var checkBox = modeRepeater.itemAt(i).children[1]
                                if (!checkBox.checked) {
                                    hiddenFlightModesList.push(modeRepeater.model[i])
                                }
                            }
                            hiddenFlightModesFact.value = hiddenFlightModesList.join(",")
                            hiddenModesLabel.calcVisible()
                        }
                    }
                }
            }

            QGCLabel {
                id:                     hiddenModesLabel
                text:                   qsTr("Some Modes Hidden")
                Layout.fillWidth:       true
                font.pointSize:         ScreenTools.smallFontPointSize
                horizontalAlignment:    Text.AlignHCenter
                visible:                false

                function calcVisible() {
                    hiddenModesLabel.visible = hiddenFlightModesList.length > 0
                }
            }
        }
    }

    Component {
        id: flightModeExpandedComponent

        ColumnLayout {
            Layout.preferredWidth:  ScreenTools.defaultFontPixelWidth * 60
            spacing:                margins / 2

            property var  qgcPal:               QGroundControl.globalPalette
            property real margins:              ScreenTools.defaultFontPixelHeight
            property var  flightModeSettings:   QGroundControl.settingsManager.flightModeSettings

            Loader {
                Layout.fillWidth:   true
                source:             _activeVehicle.expandedToolbarIndicatorSource("FlightMode")
            }

            SettingsGroupLayout {
                Layout.fillWidth:  true

                FactCheckBoxSlider {
                    Layout.fillWidth:   true
                    text:               qsTr("Click and Hold to Confirm Mode Change")
                    fact:               flightModeSettings.requireModeChangeConfirmation
                }

                RowLayout {
                    Layout.fillWidth:   true
                    enabled:            control.allowEditMode

                    QGCLabel {
                        Layout.fillWidth:   true
                        text:               qsTr("Edit Displayed Flight Modes")
                    }

                    QGCCheckBoxSlider {
                        onClicked: control.editMode = checked
                    }
                }

                LabelledButton {
                    Layout.fillWidth:   true
                    label:              qsTr("Flight Modes")
                    buttonText:         qsTr("Configure")
                    visible:            _activeVehicle.autopilotPlugin.knownVehicleComponentAvailable(AutoPilotPlugin.KnownFlightModesVehicleComponent) &&
                                            QGroundControl.corePlugin.showAdvancedUI

                    onClicked: {
                        mainWindow.showKnownVehicleComponentConfigPage(AutoPilotPlugin.KnownFlightModesVehicleComponent)
                        mainWindow.closeIndicatorDrawer()
                    }
                }
            }
        }
    }
}
