/****************************************************************************
 * DroneHub GCS — Fly View toolbar override (QGC 5.1 layout: left / center / right panels).
 *
 * Upstream structure is kept (QGCFlickable > Row[leftPanel, centerPanel, rightPanel],
 * guided-action confirm in the center, ParameterDownloadProgress overlay) so future
 * rebases stay small. DroneHub additions:
 *   • gradient scrim over the map instead of a solid bar
 *   • glass "D" mark toggling the Fly tool strip (Theme.flyToolStripExpanded)
 *   • main status next to the logo, flight mode as a glass pill in the middle
 *   • mission clock + camera-panel toggle at the right edge
 * The primary indicator chips (health / GPS / RC / battery / video) live in
 * FlyViewToolBarIndicators.qml.
 ****************************************************************************/

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Shapes
import QtQuick.Dialogs

import QGroundControl
import QGroundControl.Controls
import QGroundControl.FlyView

import Custom
import QGroundControl.Toolbar

Item {
    required property var guidedValueSlider
    /// Where the middle of the brand mark goes: above the middle of the tool strip
    property real brandCenter: 0

    id:     control
    width:  parent.width
    height: ScreenTools.toolbarHeight

    property var    _activeVehicle:     QGroundControl.multiVehicleManager.activeVehicle
    property bool   _communicationLost: _activeVehicle ? _activeVehicle.vehicleLinkManager.communicationLost : false
    /// When the link went quiet. What is on the screen after that is the last known state
    property string _lostSince: ""
    function _noteLink() { _lostSince = _communicationLost ? Qt.formatTime(new Date(), "HH:mm:ss") : "" }
    on_CommunicationLostChanged:    _noteLink()
    Component.onCompleted:          _noteLink()
    property color  _mainStatusBGColor: Theme.bgElevated
    property real   _leftRightMargin:   ScreenTools.defaultFontPixelWidth * 0.75
    property var    _guidedController:  globals.guidedControllerFlyView

    function dropMainStatusIndicatorTool() {
        mainStatusIndicator.dropMainStatusIndicator();
    }

    QGCPalette { id: qgcPal }

    // The map darkens towards the top edge; there is no bar and no hairline to cut it off.
    Rectangle {
        width:  parent.width
        height: parent.height * 2.1
        gradient: Gradient {
            GradientStop { position: 0.0;  color: Theme.toolbarScrimTop }
            GradientStop { position: 0.48; color: Theme.toolbarScrimMid }
            GradientStop { position: 1.0;  color: "transparent" }
        }
    }

    QGCFlickable {
        anchors.fill:       parent
        contentWidth:       toolBarLayout.width
        flickableDirection: Flickable.HorizontalFlick

        Row {
            id:         toolBarLayout
            height:     parent.height
            spacing:    0

            Item {
                id:     leftPanel
                width:  leftPanelLayout.implicitWidth + control._leftRightMargin * 2
                height: parent.height

                RowLayout {
                    id:                 leftPanelLayout
                    x:                  control._leftRightMargin
                    height:             parent.height
                    spacing:            ScreenTools.defaultFontPixelWidth

                    // Brand: the glass "D" mark. Tapping the brand toggles the Fly View tool strip.
                    Item {
                        id:                     currentButton
                        objectName:             "toolbar_dhgLogo"
                        Layout.preferredHeight: leftPanelLayout.height
                        Layout.preferredWidth:  Math.max(brandLogo.width + ScreenTools.defaultFontPixelWidth * 2, ScreenTools.minTouchPixels,
                                                         (control.brandCenter - leftPanelLayout.x) * 2)
                        Accessible.role:        Accessible.Button
                        Accessible.name:        Theme.appName
                        Accessible.description: qsTr("Show or hide the tool strip (I)")
                        Accessible.onPressAction: Theme.flyToolStripExpanded = !Theme.flyToolStripExpanded

                        Image {
                            id:                     brandLogo
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.horizontalCenter: parent.horizontalCenter
                            height:                 Math.round(parent.height * 0.64)
                            width:                  Math.round(height * Theme.logoAspectRatio)
                            source:                 Theme.logoSource
                            sourceSize:             Qt.size(width, height)
                            fillMode:               Image.PreserveAspectFit
                            opacity:                brandMouse.containsMouse ? 1.0 : 0.94
                        }

                        MouseArea {
                            id:                 brandMouse
                            anchors.fill:       parent
                            cursorShape:        Qt.PointingHandCursor
                            hoverEnabled:       true
                            onClicked:          Theme.flyToolStripExpanded = !Theme.flyToolStripExpanded
                        }

                        ToolTip.visible:    brandMouse.containsMouse
                        ToolTip.delay:      400
                        ToolTip.text:       Theme.flyToolStripExpanded ? qsTr("Hide tools (I)") : qsTr("Show tools (I)")
                    }

                    Rectangle {
                        Layout.preferredWidth:  1
                        Layout.preferredHeight: leftPanelLayout.height * 0.46
                        color:                  Theme.glassEdge
                    }

                    MainStatusIndicator {
                        id:                     mainStatusIndicator
                        objectName:             "toolbar_mainStatusIndicator"
                        Layout.preferredHeight: leftPanelLayout.height - Theme.spacingUnit
                    }

                    QGCButton {
                        id:         disconnectButton
                        text:       qsTr("Disconnect")
                        onClicked:  _activeVehicle.closeVehicle()
                        visible:    _activeVehicle && _communicationLost
                    }
                }
            }

            Item {
                id:     centerPanel
                // center panel takes up all remaining space in toolbar between left and right panels
                width:  Math.max(modePill.visible ? modePill.width + Theme.spacingUnit * 2 : 0, control.width - (leftPanel.width + rightPanel.width))
                height: parent.height

                // Flight mode, centred on the window as far as the side panels allow.
                Rectangle {
                    id:                     modePill
                    visible:                control._activeVehicle
                    width:                  modeRow.implicitWidth + Theme.spacingUnit * 4
                    height:                 Math.round(parent.height * 0.78)
                    anchors.verticalCenter: parent.verticalCenter
                    x:                      Math.max(0, Math.min(parent.width - width, control.width / 2 - centerPanel.x - width / 2))
                    radius:                 height / 2
                    color:                  Theme.glassPill
                    border.width:           1
                    border.color:           Theme.glassEdge

                    Row {
                        id:                 modeRow
                        anchors.centerIn:   parent
                        height:             parent.height
                        spacing:            ScreenTools.defaultFontPixelWidth * 1.25

                        Loader {
                            id:             modeLoader
                            objectName:     "toolbar_flightModeIndicator"
                            height:         parent.height
                            source:         control._activeVehicle ? "qrc:/qml/QGroundControl/Toolbar/FlightModeIndicator.qml" : ""
                            onLoaded:       item.accentColor = Qt.binding(() => control._communicationLost ? Theme.textDisabled : Theme.telemetryAccent)
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            visible:        control._communicationLost
                            text:           qsTr("last data %1").arg(control._lostSince)
                            color:          Theme.warning
                            font.family:    Theme.fontFamilyUi
                            font.pixelSize: Theme.fontBody
                        }
                        Text {
                            readonly property var  _mission:    control._guidedController ? control._guidedController.missionController : null
                            readonly property bool _onMission:  control._activeVehicle && control._activeVehicle.armed
                                                                && control._activeVehicle.flightMode === control._activeVehicle.missionFlightMode
                            anchors.verticalCenter: parent.verticalCenter
                            readonly property int  _count:      _mission && _mission.visualItems && _mission.visualItems.count > 1
                                                                ? _mission.visualItems.get(_mission.visualItems.count - 1).lastSequenceNumber : 0
                            visible:        !control._communicationLost && _onMission && _count > 0 && _mission.currentMissionIndex >= 0
                            text:           !visible ? "" : _mission.missionComplete ? qsTr("Mission complete")
                                                          : "WP " + Math.min(_mission.currentMissionIndex, _count) + " / " + _count
                            color:          Theme.textPrimary
                            font.family:    Theme.fontFamilyNumeric
                            font.pixelSize: Theme.fontBody
                        }
                        QGCColoredImage {
                            anchors.verticalCenter: parent.verticalCenter
                            width:          Theme.fontMicro
                            height:         width
                            sourceSize.height: height
                            source:         "/InstrumentValueIcons/cheveron-down.svg"
                            color:          Theme.textSecondary
                        }
                    }
                }
            }

            Item {
                id:     rightPanel
                width:  rightPanelLayout.implicitWidth
                height: parent.height

                RowLayout {
                    id:         rightPanelLayout
                    height:     parent.height - 1
                    spacing:    0

                    FlyViewToolBarIndicators {
                        id:                 flyViewIndicators
                        Layout.fillHeight:  true
                    }

                    // Mission clock — glanceable info at the right edge.
                    Item {
                        id:                     clockItem
                        Layout.fillHeight:      true
                        Layout.preferredWidth:  clockColumn.implicitWidth + Theme.spacingUnit * 2.5

                        Rectangle {   // separator from the indicator cluster
                            anchors.left:           parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            width:                  1
                            height:                 parent.height * 0.5
                            color:                  Theme.glassEdge
                        }

                        Column {
                            id:                 clockColumn
                            anchors.centerIn:   parent
                            spacing:            -1

                            NumberCell {
                                id:                         clockTime
                                widest:                     "00:00:00"
                                anchors.horizontalCenter:   parent.horizontalCenter
                                color:                      Theme.textPrimary
                                font.family:                Theme.fontFamilyNumeric
                                font.pixelSize:             Theme.fontBody
                                font.weight:                Font.DemiBold
                            }
                            NumberCell {
                                id:                         clockDate
                                widest:                     "00.00.0000"
                                anchors.horizontalCenter:   parent.horizontalCenter
                                color:                      Theme.textSecondary
                                font.family:                Theme.fontFamilyNumeric
                                font.pixelSize:             Theme.fontMicro
                            }
                        }

                        function _tick() {
                            var d = new Date()
                            clockTime.text = Qt.formatTime(d, "HH:mm:ss")
                            clockDate.text = Qt.formatDate(d, "dd.MM.yyyy")   // locale-neutral; avoids English month in the Georgian UI
                        }
                        Timer { interval: 1000; repeat: true; running: true; onTriggered: clockItem._tick() }
                        Component.onCompleted: clockItem._tick()
                    }

                    SearchButton {
                        visible:                !ScreenTools.isMobile
                        Layout.preferredHeight: Math.round(parent.height * 0.72)
                        Layout.rightMargin:     Theme.spacingUnit
                    }

                    // Engineer panel: a glass pill, teal while the panel is open
                    Item {
                        id:                     engineerToggleButton
                        Layout.fillHeight:      true
                        Layout.preferredWidth:  engineerPill.width + Theme.spacingUnit
                        Accessible.role:        Accessible.Button
                        Accessible.name:        qsTr("Engineer panel")
                        Accessible.checkable:   true
                        Accessible.checked:     Theme.flyEngineerPanelExpanded
                        Accessible.onPressAction: Theme.toggleEngineerPanel()
                        ToolTip.visible:        engineerMouse.containsMouse
                        ToolTip.delay:          400
                        ToolTip.text:           Theme.flyEngineerPanelExpanded ? qsTr("Hide engineer panel (E)") : qsTr("Show engineer panel (E)")

                        readonly property bool  _on:        Theme.flyEngineerPanelExpanded
                        readonly property color _ink:       _on ? Theme.telemetryAccent : Theme.textPrimary
                        /// Phones and narrow windows: icon only
                        readonly property bool  _withLabel: !ScreenTools.isMobile && !ScreenTools.isFakeMobile && control.width > 1100

                        Rectangle {
                            id:                     engineerPill
                            anchors.centerIn:       parent
                            height:                 Math.round(parent.height * 0.72)
                            width:                  engineerRow.implicitWidth + Theme.spacingUnit * 2.5
                            radius:                 height / 2
                            color:                  engineerMouse.containsMouse ? Qt.lighter(Theme.glassPill, 1.6) : Theme.glassPill
                            border.width:           1
                            border.color:           engineerToggleButton._on ? Theme.hudControlBorder : Theme.glassEdge

                            Row {
                                id:                 engineerRow
                                anchors.centerIn:   parent
                                spacing:            Theme.spacingUnit

                                Shape {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width:                  18
                                    height:                 18
                                    preferredRendererType:  Shape.CurveRenderer
                                    ShapePath {
                                        strokeColor:    engineerToggleButton._ink
                                        strokeWidth:    1.8
                                        fillColor:      "transparent"
                                        capStyle:       ShapePath.RoundCap
                                        joinStyle:      ShapePath.RoundJoin
                                        PathSvg { path: "M1 10H4.5L7 4L10.5 15L13 8L14.5 10H17" }
                                    }
                                }
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    visible:                engineerToggleButton._withLabel
                                    text:                   qsTr("Engineer")
                                    color:                  engineerToggleButton._ink
                                    font.family:            Theme.fontFamilyUi
                                    font.pixelSize:         Theme.fontCaption + 1
                                    font.weight:            Font.Medium
                                }
                            }
                        }

                        MouseArea {
                            id:                 engineerMouse
                            anchors.fill:       parent
                            cursorShape:        Qt.PointingHandCursor
                            hoverEnabled:       true
                            onClicked:          Theme.toggleEngineerPanel()
                        }
                    }

                    Item {
                        id:                     cameraToggleButton
                        Layout.fillHeight:      true
                        Layout.preferredWidth:  cameraPill.width
                        Layout.leftMargin:      Theme.spacingUnit * 0.5
                        Layout.rightMargin:     Theme.spacingUnit * 1.5
                        Accessible.role:        Accessible.Button
                        Accessible.name:        qsTr("Camera panel")
                        Accessible.checkable:   true
                        Accessible.checked:     Theme.flyCameraPanelExpanded
                        Accessible.onPressAction: Theme.toggleCameraPanel()
                        ToolTip.visible:        cameraMouse.containsMouse
                        ToolTip.delay:          400
                        ToolTip.text:           Theme.flyCameraPanelExpanded ? qsTr("Hide camera panel (C)") : qsTr("Show camera panel (C)")

                        Rectangle {
                            id:                     cameraPill
                            anchors.centerIn:       parent
                            height:                 Math.round(parent.height * 0.72)
                            width:                  height
                            radius:                 height / 2
                            color:                  cameraMouse.containsMouse ? Qt.lighter(Theme.glassPill, 1.6) : Theme.glassPill
                            border.width:           1
                            border.color:           Theme.flyCameraPanelExpanded ? Theme.hudControlBorder : Theme.glassEdge

                            QGCColoredImage {
                                anchors.centerIn:   parent
                                width:              Math.round(parent.width * 0.56)
                                height:             width
                                sourceSize.height:  height
                                source:             "/qmlimages/camera_video.svg"
                                color:              Theme.flyCameraPanelExpanded ? Theme.telemetryAccent : Theme.textPrimary
                            }
                        }

                        MouseArea {
                            id:                 cameraMouse
                            anchors.fill:       parent
                            cursorShape:        Qt.PointingHandCursor
                            hoverEnabled:       true
                            onClicked:          Theme.toggleCameraPanel()
                        }
                    }
                }
            }
        }
    }

    // A flight command waits here for its slide: under the toolbar, centred on the window
    GuidedActionConfirm {
        id:                         guidedActionConfirm
        anchors.top:                parent.bottom
        anchors.topMargin:          Theme.spacingUnit + globals.linkWarningHeight
        anchors.horizontalCenter:   parent.horizontalCenter
        compact:                    ScreenTools.isMobile || ScreenTools.isFakeMobile || parent.width < 900
        // Clear of the tool strip on the left and the value slider on the right
        width:                      Math.min(ScreenTools.defaultFontPixelHeight * (compact ? 32 : 41),
                                             parent.width - ScreenTools.defaultFontPixelHeight * 13)
        guidedController:           control._guidedController
        guidedValueSlider:          control.guidedValueSlider
    }

    ParameterDownloadProgress {
        anchors.fill: parent
    }
}
