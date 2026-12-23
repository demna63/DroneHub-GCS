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

    id:     control
    width:  parent.width
    height: ScreenTools.toolbarHeight

    property var    _activeVehicle:     QGroundControl.multiVehicleManager.activeVehicle
    property bool   _communicationLost: _activeVehicle ? _activeVehicle.vehicleLinkManager.communicationLost : false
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
                        Layout.preferredWidth:  Math.max(brandLogo.width + ScreenTools.defaultFontPixelWidth * 2, ScreenTools.minTouchPixels)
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
                width:  Math.max(guidedActionConfirm.visible ? guidedActionConfirm.width : (modePill.visible ? modePill.width + Theme.spacingUnit * 2 : 0), control.width - (leftPanel.width + rightPanel.width))
                height: parent.height

                GuidedActionConfirm {
                    id:                         guidedActionConfirm
                    height:                     parent.height
                    anchors.horizontalCenter:   parent.horizontalCenter
                    guidedController:           control._guidedController
                    guidedValueSlider:          control.guidedValueSlider
                    messageDisplay:             guidedActionMessageDisplay
                }

                // Flight mode, centred on the window as far as the side panels allow. It steps
                // aside while an action waits for its confirmation slide.
                Rectangle {
                    id:                     modePill
                    visible:                control._activeVehicle && !guidedActionConfirm.visible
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
                            height:         parent.height
                            source:         control._activeVehicle ? "qrc:/qml/QGroundControl/Toolbar/FlightModeIndicator.qml" : ""
                            onLoaded:       item.accentColor = Theme.telemetryAccent
                        }
                        Text {
                            readonly property var  _mission:    control._guidedController ? control._guidedController.missionController : null
                            readonly property bool _onMission:  control._activeVehicle && control._activeVehicle.armed
                                                                && control._activeVehicle.flightMode === control._activeVehicle.missionFlightMode
                            anchors.verticalCenter: parent.verticalCenter
                            visible:        _onMission && _mission && _mission.missionItemCount > 0 && _mission.currentMissionIndex >= 0
                            text:           visible ? "WP " + _mission.currentMissionIndex + " / " + _mission.missionItemCount : ""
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

                            Text {
                                id:                         clockTime
                                anchors.horizontalCenter:   parent.horizontalCenter
                                color:                      Theme.textPrimary
                                font.family:                Theme.fontFamilyNumeric
                                font.pixelSize:             Theme.fontBody
                                font.weight:                Font.DemiBold
                            }
                            Text {
                                id:                         clockDate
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
                        Layout.preferredWidth:  ScreenTools.defaultFontPixelWidth * 5.5
                        Accessible.role:        Accessible.Button
                        Accessible.name:        qsTr("Camera panel")
                        Accessible.checkable:   true
                        Accessible.checked:     Theme.flyCameraPanelExpanded
                        Accessible.onPressAction: Theme.toggleCameraPanel()
                        ToolTip.visible:        cameraMouse.containsMouse
                        ToolTip.delay:          400
                        ToolTip.text:           Theme.flyCameraPanelExpanded ? qsTr("Hide camera panel (C)") : qsTr("Show camera panel (C)")

                        Image {
                            source:             "/qmlimages/camera_video.svg"
                            anchors.fill:       parent
                            anchors.margins:    Math.max(4, cameraToggleButton.height * 0.18)
                            fillMode:           Image.PreserveAspectFit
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

    // The guided action message display is outside of the GuidedActionConfirm control so that it doesn't end up as
    // part of the Flickable
    Rectangle {
        id:                         guidedActionMessageDisplay
        anchors.top:                control.bottom
        anchors.topMargin:          _margins
        x:                          control.mapFromItem(guidedActionConfirm.parent, guidedActionConfirm.x, 0).x + (guidedActionConfirm.width - guidedActionMessageDisplay.width) / 2
        width:                      messageLabel.contentWidth + (_margins * 2)
        height:                     messageLabel.contentHeight + (_margins * 2)
        color:                      Theme.chromeGlass
        radius:                     ScreenTools.defaultBorderRadius
        visible:                    guidedActionConfirm.visible

        QGCLabel {
            id:         messageLabel
            x:          _margins
            y:          _margins
            width:      ScreenTools.defaultFontPixelWidth * 30
            wrapMode:   Text.WordWrap
            text:       guidedActionConfirm.message
        }

        PropertyAnimation {
            id:         messageOpacityAnimation
            target:     guidedActionMessageDisplay
            property:   "opacity"
            from:       1
            to:         0
            duration:   500
        }

        Timer {
            id:             messageFadeTimer
            interval:       4000
            onTriggered:    messageOpacityAnimation.start()
        }
    }

    ParameterDownloadProgress {
        anchors.fill: parent
    }
}
