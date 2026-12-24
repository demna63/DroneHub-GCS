/****************************************************************************
 * DroneHub GCS — Fly View widget layer (collapsible left tool strip; on the right either the
 * camera panel or the engineer panel).
 ****************************************************************************/

import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

import QtLocation
import QtPositioning
import QtQuick.Window
import QtQml.Models

import QGroundControl
import QGroundControl.Controls
import QGroundControl.FlyView
import QGroundControl.FlightMap
import QGroundControl.Viewer3D

import Custom

// This is the ui overlay layer for the widgets/tools for Fly View
Item {
    id: _root

    property var    parentToolInsets
    property var    totalToolInsets:        _totalToolInsets
    property var    mapControl
    property var    viewer3DCameraController
    /// From the HUD layer: height of the collapsed HUD at the bottom, and its width
    property real   hudFootprint:           0
    property real   hudWidth:               0
    /// Middle of the tool strip, for the brand mark above it; the same when the strip is hidden
    readonly property real toolStripCenter: x + toolStrip.x + toolStrip.width / 2

    property var    _activeVehicle:         QGroundControl.multiVehicleManager.activeVehicle
    property var    _planMasterController:  globals.planMasterControllerFlyView
    property var    _missionController:     _planMasterController.missionController
    property var    _geoFenceController:    _planMasterController.geoFenceController
    property var    _rallyPointController:  _planMasterController.rallyPointController
    property var    _guidedController:      globals.guidedControllerFlyView
    property real   _margins:               ScreenTools.defaultFontPixelWidth / 2
    property real   _toolsMargin:           ScreenTools.defaultFontPixelWidth * 0.75
    property rect   _centerViewport:        Qt.rect(0, 0, width, height)
    property real   _rightPanelWidth:       ScreenTools.defaultFontPixelWidth * 30
    property real   _layoutMargin:          ScreenTools.defaultFontPixelWidth * 0.75
    property bool   _layoutSpacing:         ScreenTools.defaultFontPixelWidth
    property bool   _showSingleVehicleUI:   true

    QGCToolInsets {
        id:                     _totalToolInsets
        leftEdgeTopInset:       toolStrip.leftEdgeTopInset
        leftEdgeCenterInset:    toolStrip.leftEdgeCenterInset
        leftEdgeBottomInset:    virtualJoystickMultiTouch.visible ? virtualJoystickMultiTouch.leftEdgeBottomInset : parentToolInsets.leftEdgeBottomInset
        rightEdgeTopInset:      Math.max(topRightPanel.visible ? topRightPanel.rightEdgeTopInset : 0,
                                    topRightColumnLayout.rightEdgeTopInset, engineerPanel.rightEdgeInset)
        rightEdgeCenterInset:   Math.max(topRightPanel.visible ? topRightPanel.rightEdgeCenterInset : 0,
                                    topRightColumnLayout.rightEdgeCenterInset, engineerPanel.rightEdgeInset)
        rightEdgeBottomInset:   Math.max(bottomRightRowLayout.rightEdgeBottomInset, engineerPanel.rightEdgeBottomInset)
        topEdgeLeftInset:       toolStrip.topEdgeLeftInset
        topEdgeCenterInset:     mapScale.topEdgeCenterInset
        topEdgeRightInset:      Math.max(topRightPanel.visible ? topRightPanel.topEdgeRightInset : 0,
                                    topRightColumnLayout.topEdgeRightInset)
        bottomEdgeLeftInset:    virtualJoystickMultiTouch.visible ? virtualJoystickMultiTouch.bottomEdgeLeftInset : parentToolInsets.bottomEdgeLeftInset
        bottomEdgeCenterInset:  bottomRightRowLayout.bottomEdgeCenterInset
        bottomEdgeRightInset:   virtualJoystickMultiTouch.visible ? virtualJoystickMultiTouch.bottomEdgeRightInset : bottomRightRowLayout.bottomEdgeRightInset
    }

    FlyViewTopRightPanel {
        id:                     topRightPanel
        anchors.top:            parent.top
        anchors.right:          parent.right
        maximumHeight:          parent.height - (bottomRightRowLayout.height + _margins * 4)

        property real topEdgeRightInset:    height + _layoutMargin
        property real rightEdgeTopInset:    width + _layoutMargin
        property real rightEdgeCenterInset: rightEdgeTopInset
    }

    FlyViewTopRightColumnLayout {
        id:                 topRightColumnLayout
        anchors.top:        parent.top
        anchors.right:      parent.right
        spacing:            _layoutSpacing
        // Stay visible until the fade-out ends: bound to the setting it vanished at once on close
        visible:            !topRightPanel.visible
                            && !QGroundControl.videoManager.fullScreen
                            && opacity > 0
        enabled:            Theme.flyCameraPanelExpanded
        opacity:            Theme.flyCameraPanelExpanded ? 1.0 : 0.0
        scale:              Theme.flyCameraPanelExpanded ? 1.0 : 0.96
        transformOrigin:    Item.TopRight
        Behavior on opacity { NumberAnimation { duration: Theme.motionPanel; easing.type: Easing.OutCubic } }
        Behavior on scale { NumberAnimation { duration: Theme.motionPanel; easing.type: Easing.OutCubic } }

        property bool _panelOpen: !topRightPanel.visible
                && !QGroundControl.videoManager.fullScreen
                && Theme.flyCameraPanelExpanded
        property real topEdgeRightInset:    _panelOpen ? childrenRect.height + _layoutMargin : 0
        property real rightEdgeTopInset:    _panelOpen ? width + _layoutMargin : 0
        property real rightEdgeCenterInset: rightEdgeTopInset
    }

    // Engineer panel: same right edge as the camera panel (Theme keeps the two exclusive)
    EngineerPanel {
        id:             engineerPanel
        anchors.top:    parent.top
        x:              parent.width - width - _layoutMargin + (1 - progress) * Theme.spacingUnit * 3
        z:              QGroundControl.zOrderWidgets
        // A narrow window has no room for the HUD beside the panel: the panel ends above it
        readonly property bool _sharesHudRow: _root.width - width - _layoutMargin * 2 < _root.hudWidth + _layoutMargin * 2
        maxHeight:      _sharesHudRow ? Math.max(Theme.spacingUnit * 15, parent.height - _root.hudFootprint - _layoutMargin) : parent.height
        mapControl:     _root.mapControl
        glassAvailable: Qt.platform.os !== "wasm" && !!_root.mapControl && !!_root.mapControl.pipState
                        && _root.mapControl.pipState.state === _root.mapControl.pipState.fullState
        open:           Theme.flyEngineerPanelExpanded && !QGroundControl.videoManager.fullScreen

        // From the target state, not the animation: the HUD moves once, in step with it
        readonly property real rightEdgeInset:          open ? width + _layoutMargin : 0
        /// Moves the HUD left when both fit on the bottom row
        readonly property real rightEdgeBottomInset:    open && !_sharesHudRow && height > parent.height - _root.hudFootprint ? rightEdgeInset : 0
    }

    Shortcut {
        sequences:  ["E", "ე"]    // second one: Georgian keyboard layout
        onActivated: Theme.toggleEngineerPanel()
    }

    Shortcut {
        sequences:  ["C", "ც"]    // second one: Georgian keyboard layout
        onActivated: Theme.toggleCameraPanel()
    }

    FlyViewBottomRightRowLayout {
        id:                 bottomRightRowLayout
        visible:            false
        anchors.margins:    _layoutMargin
        anchors.bottom:     parent.bottom
        anchors.right:      parent.right
        spacing:            _layoutSpacing

        property real bottomEdgeRightInset:     0
        property real bottomEdgeCenterInset:    0
        property real rightEdgeBottomInset:     0
    }

    FlyViewMissionCompleteDialog {
        missionController:      _missionController
        geoFenceController:     _geoFenceController
        rallyPointController:   _rallyPointController
    }

    // Prevent the map's PinchHandler from stealing touch grabs from the joystick pads (issue #13450)
    Binding {
        target:   mapControl
        property: "pinchZoomDisabledByVirtualJoysticks"
        value:    virtualJoystickMultiTouch.visible && virtualJoystickMultiTouch.item && virtualJoystickMultiTouch.item.stickActive
    }

    //-- Virtual Joystick
    Loader {
        id:                         virtualJoystickMultiTouch
        z:                          QGroundControl.zOrderTopMost + 1
        anchors.right:              parent.right
        anchors.rightMargin:        anchors.leftMargin
        height:                     Math.min(parent.height * 0.25, ScreenTools.defaultFontPixelWidth * 16)
        visible:                    _virtualJoystickEnabled && !QGroundControl.videoManager.fullScreen && !(_activeVehicle ? _activeVehicle.usingHighLatencyLink : false)
        anchors.bottom:             parent.bottom
        anchors.bottomMargin:       bottomLoaderMargin
        anchors.left:               parent.left
        anchors.leftMargin:         ( y > toolStrip.y + toolStrip.height ? toolStrip.width / 2 : toolStrip.width * 1.05 + toolStrip.x)
        source:                     "qrc:/qml/QGroundControl/FlyView/VirtualJoystick.qml"
        active:                     _virtualJoystickEnabled && !(_activeVehicle ? _activeVehicle.usingHighLatencyLink : false)

        property real bottomEdgeLeftInset:     parent.height-y
        property bool autoCenterThrottle:      QGroundControl.settingsManager.appSettings.virtualJoystickAutoCenterThrottle.rawValue
        property bool leftHandedMode:          QGroundControl.settingsManager.appSettings.virtualJoystickLeftHandedMode.rawValue
        property bool _virtualJoystickEnabled: QGroundControl.settingsManager.appSettings.virtualJoystick.rawValue
        property real bottomEdgeRightInset:    parent.height-y
        readonly property bool _pipActive:     parentToolInsets
                                                    && parentToolInsets.bottomEdgeLeftInset > 0
        property var  _pipViewMargin:          _pipActive
                                                    ? parentToolInsets.bottomEdgeLeftInset + ScreenTools.defaultFontPixelHeight * 2
                                                    : bottomRightRowLayout.height + ScreenTools.defaultFontPixelHeight * 1.5

        property var  bottomLoaderMargin:      _pipViewMargin >= parent.height / 2 ? parent.height / 2 : _pipViewMargin

        // Width is difficult to access directly hence this hack which may not work in all circumstances
        property real leftEdgeBottomInset:  visible ? bottomEdgeLeftInset + width/18 - ScreenTools.defaultFontPixelHeight*2 : 0
        property real rightEdgeBottomInset: visible ? bottomEdgeRightInset + width/18 - ScreenTools.defaultFontPixelHeight*2 : 0
        property real rootWidth:            _root.width
        property var  itemX:                virtualJoystickMultiTouch.x   // real X on screen

        onRootWidthChanged: virtualJoystickMultiTouch.status == Loader.Ready && visible ? virtualJoystickMultiTouch.item.uiTotalWidth = rootWidth : undefined
        onItemXChanged:     virtualJoystickMultiTouch.status == Loader.Ready && visible ? virtualJoystickMultiTouch.item.uiRealX = itemX : undefined

        //Loader status logic
        onLoaded: {
            if (virtualJoystickMultiTouch.visible) {
                virtualJoystickMultiTouch.item.calibration = true
                virtualJoystickMultiTouch.item.uiTotalWidth = rootWidth
                virtualJoystickMultiTouch.item.uiRealX = itemX
            } else {
                virtualJoystickMultiTouch.item.calibration = false
            }
        }
    }

    FlyViewToolStrip {
        id:                     toolStrip
        anchors.left:           parent.left
        anchors.top:            parent.top
        z:                      QGroundControl.zOrderWidgets
        maxHeight:              parent.height - y - parentToolInsets.bottomEdgeLeftInset - _toolsMargin
        visible:                !QGroundControl.videoManager.fullScreen && opacity > 0
        enabled:                Theme.flyToolStripExpanded
        opacity:                Theme.flyToolStripExpanded ? 1.0 : 0.0
        scale:                  Theme.flyToolStripExpanded ? 1.0 : 0.96
        transformOrigin:        Item.TopLeft
        Behavior on opacity { NumberAnimation { duration: Theme.motionPanel; easing.type: Easing.OutCubic } }
        Behavior on scale { NumberAnimation { duration: Theme.motionPanel; easing.type: Easing.OutCubic } }

        onDisplayPreFlightChecklist: {
            if (!preFlightChecklistLoader.active) {
                preFlightChecklistLoader.active = true
            }
            preFlightChecklistLoader.item.open()
        }

        property bool _stripOpen: Theme.flyToolStripExpanded
                && !QGroundControl.videoManager.fullScreen
        property real topEdgeLeftInset:     _stripOpen ? y + height : 0
        Binding {
            target:     Theme
            property:   "flyToolStripRight"
            value:      toolStrip._stripOpen ? _root.x + toolStrip.x + toolStrip.width : 0
        }
        property real leftEdgeTopInset:     _stripOpen ? x + width : 0
        property real leftEdgeCenterInset:  leftEdgeTopInset
    }

    Connections {
        target: mainWindow
        function onPreFlightChecklistRequest() { toolStrip.displayPreFlightChecklist() }
    }

    Shortcut {
        sequences:  ["I", "ი"]    // second one: Georgian keyboard layout
        onActivated: Theme.flyToolStripExpanded = !Theme.flyToolStripExpanded
    }

    VehicleWarnings {
        // Top centre, not the map centre: there it covered the vehicle marker
        anchors.top:                parent.top
        anchors.topMargin:          _toolsMargin
        anchors.horizontalCenter:   parent.horizontalCenter
        z:                          QGroundControl.zOrderTopMost
    }

    MapScale {
        id:                 mapScale
        anchors.left:       toolStrip.right
        anchors.leftMargin: _toolsMargin
        anchors.top:        parent.top
        mapControl:         _mapControl
        autoHide:           true
        visible:            !ScreenTools.isTinyScreen && QGroundControl.corePlugin.options.flyView.showMapScale && QGCViewer3DManager.displayMode !== QGCViewer3DManager.View3D && mapControl.pipState.state === mapControl.pipState.fullState

        property real topEdgeCenterInset: visible ? y + height : 0
    }

    Viewer3DScaleBar {
        objectName:         "viewer3DScaleBar"
        anchors.left:       toolStrip.right
        anchors.leftMargin: _toolsMargin
        anchors.top:        parent.top
        controller:         _root.viewer3DCameraController
        autoHide:           true
        visible:            !ScreenTools.isTinyScreen && QGroundControl.corePlugin.options.flyView.showMapScale && QGCViewer3DManager.displayMode === QGCViewer3DManager.View3D && !!_root.viewer3DCameraController
    }

    Loader {
        id: preFlightChecklistLoader
        sourceComponent: preFlightChecklistPopup
        active: false
    }

    Component {
        id: preFlightChecklistPopup
        FlyViewPreFlightChecklistPopup {
        }
    }
}
