/****************************************************************************
 * DroneHub GCS — Fly View root (PiP video above HUD overlay).
 ****************************************************************************/

import QtQuick
import QtQuick.Effects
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
import QGroundControl.Toolbar
import QGroundControl.Viewer3D
import Custom

Item {
    id: _root

    readonly property bool _is3DMode:       QGCViewer3DManager.displayMode === QGCViewer3DManager.View3D
    readonly property bool _keepSceneAlive: QGroundControl.settingsManager.viewer3DSettings.keepSceneAlive.rawValue

    // These should only be used by MainRootWindow
    property var planController:    _planController
    property var guidedController:  _guidedController

    /// Application Settings are open over this view: only the map and the instruments stay, in the
    /// part of the window to the right of settingsInset. With no inset there is no room for them.
    property bool           settingsOpen:   false
    property real           settingsInset:  0
    readonly property bool  mapIsMainView:  _mainWindowIsMap && !_is3DMode
    readonly property var   mapView:        mapControl

    PlanMasterController {
        id:                     _planController
        flyView:                true
        Component.onCompleted:  start()
    }

    property bool   _mainWindowIsMap:       mapControl.pipState.state === mapControl.pipState.fullState
    property bool   _isFullWindowItemDark:  _mainWindowIsMap ? mapControl.isSatelliteMap : true
    property var    _activeVehicle:         QGroundControl.multiVehicleManager.activeVehicle
    property var    _missionController:     _planController.missionController
    property var    _geoFenceController:    _planController.geoFenceController
    property var    _rallyPointController:  _planController.rallyPointController
    property real   _margins:               ScreenTools.defaultFontPixelWidth / 2
    property var    _guidedController:      guidedActionsController
    property var    _guidedValueSlider:     guidedValueSlider
    property var    _widgetLayer:           widgetLayer
    property real   _toolsMargin:           ScreenTools.defaultFontPixelWidth * 0.75
    property rect   _centerViewport:        Qt.rect(0, 0, width, height)
    property real   _rightPanelWidth:       ScreenTools.defaultFontPixelWidth * 30
    property var    _mapControl:            mapControl
    property real   _widgetMargin:          ScreenTools.defaultFontPixelWidth * 0.75

    property real   _fullItemZorder:    0
    property real   _pipItemZorder:     QGroundControl.zOrderWidgets

    function _calcCenterViewPort() {
        var newToolInset = Qt.rect(0, 0, width, height)
        toolstrip.adjustToolInset(newToolInset)
    }

    function dropMainStatusIndicatorTool() {
        toolbar.dropMainStatusIndicatorTool();
    }

    QGCToolInsets {
        id:                     _toolInsets
        topEdgeLeftInset:       toolbar.height
        topEdgeCenterInset:     topEdgeLeftInset
        topEdgeRightInset:      topEdgeLeftInset
        leftEdgeBottomInset:    _pipView.leftEdgeBottomInset
        bottomEdgeLeftInset:    _pipView.bottomEdgeLeftInset
    }

    // While the settings are open the vehicle is kept in the visible part of the map
    QGCToolInsets {
        id:                     _settingsInsets
        leftEdgeTopInset:       _root.settingsInset
        leftEdgeCenterInset:    _root.settingsInset
        leftEdgeBottomInset:    _root.settingsInset
        bottomEdgeCenterInset:  customOverlay.visible ? customOverlay.hudFootprint : 0
    }
    // What was in the middle of the map moves to the middle of the part that stays visible, and back
    property real _shiftedInset: 0
    onSettingsInsetChanged: {
        const shift = (settingsInset - _shiftedInset) / 2
        _shiftedInset = settingsInset
        if (shift !== 0 && mapIsMainView && mapControl.width > 0) {
            mapControl.center = mapControl.toCoordinate(Qt.point(mapControl.width / 2 - shift, mapControl.height / 2), false /* clipToViewPort */)
        }
    }
    // "Keep map centered on vehicle" would pull the vehicle back under the settings. Without it
    // FlyViewMap recentres inside the insets above.
    Binding {
        target:     mapControl
        property:   "_keepMapCenteredOnVehicle"
        value:      false
        when:       _root.settingsInset > 0
    }
    QGCToolInsets { id: _noInsets }

    Item {
        id:                 mapHolder
        anchors.fill:       parent

        FlyViewMap {
            id:                     mapControl
            planMasterController:   _planController
            rightPanelWidth:        ScreenTools.defaultFontPixelHeight * 9
            pipView:                _pipView
            pipMode:                !_mainWindowIsMap
            toolInsets:             _root.settingsInset > 0 ? _settingsInsets : customOverlay.totalToolInsets
            mapName:                "FlightDisplayView"
            enabled:                !_is3DMode
            visible:                !_is3DMode
        }

        FlyViewVideo {
            id:         videoControl
            pipView:    _pipView
        }

        PipView {
            id:                     _pipView
            anchors.left:           parent.left
            anchors.bottom:         parent.bottom
            anchors.margins:        _toolsMargin
            item1IsFullSettingsKey: "MainFlyWindowIsMap"
            item1:                  mapControl
            item2:                  QGroundControl.videoManager.hasVideo ? videoControl : null
            show:                   !_root.settingsOpen && QGroundControl.videoManager.hasVideo && !QGroundControl.videoManager.fullScreen &&
                                        (videoControl.pipState.state === videoControl.pipState.pipState || mapControl.pipState.state === mapControl.pipState.pipState)
            z:                      _fullItemZorder + 4
            // About two thirds of the instrument cluster (16:9): clearly smaller than the lens.
            // A manual resize via the PiP handle overrides this binding; so would PipView's own
            // clamp at 10 % of the width, hence the 12 % floor.
            _pipSize:               customOverlay.hudCompactDockHeight > 0
                                        ? Math.max(parent.width * 0.12, Math.min(customOverlay.hudCompactDockHeight * 16 / 9, parent.width * 0.4, _pipMaxWidth))
                                        : Math.min(parent.width * 0.2, _pipMaxWidth)
            // Manual resize limit (fraction of parent width). Upstream allows 75 % of the width,
            // which on a short landscape phone is taller than the whole screen and buries the HUD
            // and tool strip. Also cap by height: at most ~45 % of the view height (16:9 PiP).
            readonly property real _pipMaxWidth: Math.min(parent.width * 0.75, parent.height * 0.45 * 16 / 9)
            _maxSize:               parent.width > 0 ? _pipMaxWidth / parent.width : 0.75

            // Collapsed PiP leaves only the small "show" button (2 × font height) — don't
            // reserve the full PiP footprint, so the HUD can re-centre.
            readonly property real _visibleWidth:  _isExpanded ? width  : ScreenTools.defaultFontPixelHeight * 2
            readonly property real _visibleHeight: _isExpanded ? height : ScreenTools.defaultFontPixelHeight * 2
            property real leftEdgeBottomInset: visible ? _visibleWidth + anchors.margins : 0
            property real bottomEdgeLeftInset: visible ? _visibleHeight + anchors.margins : 0

            // Rounded corners matching the HUD dock: render the PiP (video or map) through
            // a rounded-rect alpha mask. Interaction is unaffected (layer is render-only).
            layer.enabled:  visible
            layer.effect: MultiEffect {
                maskEnabled:        true
                maskSource:         pipCornerMask
                maskThresholdMin:   0.5
                maskSpreadAtMin:    1.0
            }
        }

        // The picture stopped: a pilot needs the map then, not an empty screen. The picture that comes back does not take
        // the main view by itself, the pilot may be looking at the map.
        QtObject {
            id: videoWatch
            readonly property bool decoding:    QGroundControl.videoManager.decoding
            readonly property bool wanted:      QGroundControl.videoManager.hasVideo
            property bool   had:                false   ///< there was a picture since the source was set up
            property bool   lost:               false
            property string message:            ""

            onDecodingChanged: {
                if (decoding) {
                    lostTimer.stop()
                    if (!had && !_pipView._isExpanded && !_pipView.collapsedByHand) {
                        _pipView._isExpanded = true     // for this run only, the saved choice stays
                    }
                    had = true
                    if (lost) {
                        lost = false
                        show(qsTr("The video is back"))
                    }
                } else if (had && !popOutTimer.running) {
                    lostTimer.restart()
                }
            }
            // Another source, or none: that is no loss
            onWantedChanged: { lostTimer.stop(); had = decoding; lost = false; message = "" }

            function show(text) {
                message = text
                messageTimer.restart()
            }
            function pictureLost() {
                if (decoding || !wanted) {
                    return
                }
                lost = true
                const videoWasMain = videoControl.pipState.state === videoControl.pipState.fullState
                if (videoWasMain) {
                    QGroundControl.videoManager.fullScreen = false
                    _pipView._swapPip()
                }
                show(videoWasMain ? qsTr("Video lost. The map is in the main view") : qsTr("Video lost"))
                if (_activeVehicle && _activeVehicle.armed) {
                    QGroundControl.corePlugin.speak(qsTr("Video lost"))
                }
            }
        }
        Timer { id: lostTimer;      interval: 2500; onTriggered: videoWatch.pictureLost() }
        Timer { id: messageTimer;   interval: 8000; onTriggered: videoWatch.message = "" }
        // Moving the video to a window of its own and back starts the stream anew
        Timer { id: popOutTimer;    interval: 10000; onTriggered: if (videoWatch.had && !videoWatch.decoding) { videoWatch.pictureLost() } }
        Connections {
            target: videoControl.pipState
            function onWindowAboutToOpen()  { lostTimer.stop(); popOutTimer.restart() }
            function onWindowAboutToClose() { lostTimer.stop(); popOutTimer.restart() }
        }

        Rectangle {
            objectName:         "flyView_videoMessage"
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top:        parent.top
            anchors.topMargin:  toolbar.height + _widgetMargin * 2
            z:                  _fullItemZorder + 5
            width:              videoMessageText.width + ScreenTools.defaultFontPixelHeight * 2
            height:             videoMessageText.height + ScreenTools.defaultFontPixelHeight
            radius:             Theme.toastRadius
            color:              Theme.toastFill
            border.width:       1
            border.color:       videoWatch.lost ? Theme.warning : Theme.telemetryAccent
            visible:            videoWatch.message !== "" && !_root.settingsOpen

            Accessible.role:    Accessible.AlertMessage
            Accessible.name:    videoWatch.message

            Text {
                id:                 videoMessageText
                anchors.centerIn:   parent
                text:               videoWatch.message
                color:              Theme.textPrimary
                font.family:        Theme.fontFamilyUi
                font.pixelSize:     Theme.fontBody
                font.weight:        Font.Medium
            }
        }

        Shortcut {
            sequences:  ["V", "ვ"]    // second one: Georgian keyboard layout
            enabled:    _pipView.show
            onActivated: _pipView._swapPip()
        }

        Item {
            id:             pipCornerMask
            width:          _pipView.width
            height:         _pipView.height
            visible:        false
            layer.enabled:  true

            Rectangle {
                anchors.fill:   parent
                radius:         customOverlay.hudCornerRadius
                antialiasing:   true
            }
        }

        // Hairline edge — same glass edge as the HUD dock.
        Rectangle {
            anchors.fill:   _pipView
            visible:        _pipView.visible && _pipView._isExpanded   // no empty frame when collapsed
            z:              _pipView.z + 1
            radius:         customOverlay.hudCornerRadius
            color:          "transparent"
            border.width:   1
            border.color:   "#40FFFFFF"
            antialiasing:   true
        }

        FlyViewWidgetLayer {
            id:                     widgetLayer
            anchors.top:            parent.top
            anchors.bottom:         parent.bottom
            anchors.left:           parent.left
            anchors.right:          guidedValueSlider.visible ? guidedValueSlider.left : parent.right
            anchors.margins:        _widgetMargin
            anchors.topMargin:      toolbar.height + _widgetMargin
            z:                      _fullItemZorder + 2
            parentToolInsets:       _toolInsets
            mapControl:             _mapControl
            hudFootprint:           customOverlay.hudFootprint
            hudWidth:               customOverlay.hudCollapsedWidth
            viewer3DCameraController: viewer3DLoader.item ? viewer3DLoader.item.cameraController : null
            visible:                !QGroundControl.videoManager.fullScreen && !_root.settingsOpen
        }

        FlyViewCustomLayer {
            id:                 customOverlay
            anchors.top:        widgetLayer.top
            anchors.bottom:     widgetLayer.bottom
            anchors.right:      widgetLayer.right
            anchors.left:       widgetLayer.left
            anchors.leftMargin: _root.settingsInset
            compact:            _root.settingsInset > 0
            z:                  _fullItemZorder + 2
            parentToolInsets:   _root.settingsOpen ? _noInsets : widgetLayer.totalToolInsets
            mapControl:         _mapControl
            dockBottomMargin:   _pipView.anchors.margins
            visible:            !QGroundControl.videoManager.fullScreen && (!_root.settingsOpen || _root.settingsInset > 0)
        }

        // Development tool for visualizing the insets for a paticular layer, show if needed
        FlyViewInsetViewer {
            id:                     widgetLayerInsetViewer
            anchors.top:            parent.top
            anchors.bottom:         parent.bottom
            anchors.left:           parent.left
            anchors.right:          guidedValueSlider.visible ? guidedValueSlider.left : parent.right
            z:                      widgetLayer.z + 1
            insetsToView:           widgetLayer.totalToolInsets
            visible:                false
        }

        GuidedActionsController {
            id:                 guidedActionsController
            missionController:  _missionController
            guidedValueSlider:     _guidedValueSlider
        }

        //-- Guided value slider (e.g. altitude)
        GuidedValueSlider {
            id:                 guidedValueSlider
            anchors.right:      parent.right
            anchors.top:        parent.top
            anchors.bottom:     parent.bottom
            anchors.topMargin:  toolbar.height + _widgetMargin
            anchors.rightMargin: _widgetMargin * 2
            anchors.bottomMargin: _widgetMargin * 2
            z:                  QGroundControl.zOrderTopMost
            visible:            false
        }

        Loader {
            id:           viewer3DLoader
            z:            1
            anchors.fill: parent
            visible:      _is3DMode
        }

        // The 3D view puts the vehicle and its mission into the part that the panels leave free
        Binding { target: viewer3DLoader.item; when: !!viewer3DLoader.item; property: "leftInset";   value: customOverlay.totalToolInsets.leftEdgeCenterInset }
        Binding { target: viewer3DLoader.item; when: !!viewer3DLoader.item; property: "rightInset";  value: customOverlay.totalToolInsets.rightEdgeCenterInset }
        Binding { target: viewer3DLoader.item; when: !!viewer3DLoader.item; property: "topInset";    value: toolbar.height }
        Binding { target: viewer3DLoader.item; when: !!viewer3DLoader.item; property: "bottomInset"; value: customOverlay.visible ? customOverlay.hudFootprint : 0 }

        Connections {
            target: QGCViewer3DManager
            function onDisplayModeChanged() {
                if (QGCViewer3DManager.displayMode === QGCViewer3DManager.View3D) {
                    if (!viewer3DLoader.item) {
                        viewer3DLoader.setSource("qrc:/qml/QGroundControl/Viewer3D/Models3D/Viewer3DModel.qml")
                    }
                } else if (!_keepSceneAlive) {
                    viewer3DLoader.source = ""
                }
            }
        }
    }

    FlyViewToolBar {
        id:                 toolbar
        guidedValueSlider:  _guidedValueSlider
        brandCenter:        widgetLayer.toolStripCenter
        visible:            !QGroundControl.videoManager.fullScreen && !_root.settingsOpen
    }
}
