/****************************************************************************
 * DroneHub GCS — Plan View toolbar: like the one of the Fly View it lies on the map (5.1 layout kept).
 ****************************************************************************/

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

import QGroundControl
import QGroundControl.Controls
import QGroundControl.PlanView

import Custom
import QGroundControl.Toolbar

Rectangle {
    id: _root
    width: parent.width
    height: ScreenTools.toolbarHeight
    color: "transparent"

    property var planMasterController
    /// Where the middle of the brand mark goes: above the middle of the tool strip
    property real brandCenter: 0
    property bool showRallyPointsHelp: false

    signal toolbarButtonClicked()

    property var _activeVehicle: QGroundControl.multiVehicleManager.activeVehicle
    property real _controllerProgressPct: planMasterController.missionController.progressPct

    QGCPalette { id: qgcPal }

    // The map darkens towards the top edge, as on the Fly View
    Rectangle {
        width:  parent.width
        height: parent.height * 2.1
        gradient: Gradient {
            GradientStop { position: 0.0;  color: Theme.toolbarScrimTop }
            GradientStop { position: 0.48; color: Theme.toolbarScrimMid }
            GradientStop { position: 1.0;  color: "transparent" }
        }
    }
    DeadMouseArea { anchors.fill: parent }

    Image {
        id:                     brandMark
        x:                      Math.max(ScreenTools.defaultFontPixelWidth, _root.brandCenter - width / 2)
        anchors.verticalCenter: parent.verticalCenter
        height:                 Math.round(parent.height * 0.64)
        width:                  Math.round(height * Theme.logoAspectRatio)
        source:                 Theme.logoSource
        sourceSize:             Qt.size(width, height)
        fillMode:               Image.PreserveAspectFit
        visible:                !ScreenTools.isMobile && !ScreenTools.isFakeMobile
        opacity:                markMouse.containsMouse ? 1.0 : 0.94

        Accessible.role:            Accessible.Button
        Accessible.name:            qsTr("Fly")
        Accessible.onPressAction:   mainWindow.showFlyView()

        QGCMouseArea {
            id:                 markMouse
            anchors.fill:       parent
            anchors.margins:    -ScreenTools.defaultFontPixelWidth
            hoverEnabled:       true
            cursorShape:        Qt.PointingHandCursor
            onClicked:          mainWindow.showFlyView()
        }
    }

    // Replaces the stock QGC logo button: DroneHub plan view leaves via an explicit back button.
    Item {
        id:         qgcButton
        objectName: "toolbar_exitPlan"
        x:          brandMark.visible ? Math.max(brandMark.x + brandMark.width, _root.brandCenter * 2) : 0
        height:     parent.height
        width:      exitPlanPill.width + ScreenTools.defaultFontPixelWidth * 2

        Rectangle {
            id:                     exitPlanPill
            anchors.left:           parent.left
            anchors.leftMargin:     ScreenTools.defaultFontPixelWidth
            anchors.verticalCenter: parent.verticalCenter
            height:                 Math.round(parent.height * 0.8)
            width:                  viewButtonRow.width + ScreenTools.defaultFontPixelHeight * 2.2
            radius:                 height / 2
            color:                  planExitMouse.containsMouse ? Theme.bgElevated : Theme.glassPill
            border.width:           1
            border.color:           Theme.glassEdge
            Behavior on color        { ColorAnimation { duration: 150 } }
            Behavior on border.color { ColorAnimation { duration: 150 } }

            Row {
                id:                 viewButtonRow
                anchors.centerIn:   parent
                spacing:            Math.round(ScreenTools.defaultFontPixelHeight * 0.55)

                QGCColoredImage {
                    anchors.verticalCenter: parent.verticalCenter
                    width:                  Math.round(ScreenTools.defaultFontPixelHeight * 1.1)
                    height:                 width
                    sourceSize.height:      height
                    source:                 "/InstrumentValueIcons/arrow-thin-left.svg"
                    color:                  Theme.textPrimary
                }
                QGCLabel {
                    anchors.verticalCenter: parent.verticalCenter
                    text:                   qsTr("Fly")
                    font.family:            Theme.fontFamilyUi
                    font.pointSize:         ScreenTools.defaultFontPointSize * 1.25
                    font.weight:            Font.Medium
                    color:                  Theme.textPrimary
                }
            }

            QGCMouseArea {
                id:           planExitMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape:  Qt.PointingHandCursor
                onClicked:    mainWindow.showFlyView()
            }
        }
    }

    QGCFlickable {
        id: toolsFlickable
        anchors.bottomMargin: 1
        anchors.left: qgcButton.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.right: searchButton.left
        anchors.rightMargin: ScreenTools.defaultFontPixelWidth
        contentWidth: toolIndicators.width
        flickableDirection: Flickable.HorizontalFlick

        PlanToolBarIndicators {
            id: toolIndicators
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            planMasterController: _root.planMasterController
            showRallyPointsHelp: _root.showRallyPointsHelp
            onToolbarButtonClicked: _root.toolbarButtonClicked()
        }
    }

    SearchButton {
        id:                     searchButton
        anchors.right:          parent.right
        anchors.rightMargin:    Theme.spacingUnit * 1.5
        anchors.verticalCenter: parent.verticalCenter
        height:                 Math.round(parent.height * 0.72)
        visible:                !ScreenTools.isMobile
        width:                  visible ? implicitWidth : 0
        showLabel:              parent.width > ScreenTools.defaultFontPixelHeight * 60
    }

    // Small mission download progress bar
    Rectangle {
        id: progressBar
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        height: 4
        width: _controllerProgressPct * parent.width
        color: qgcPal.colorGreen
        visible: false

        onVisibleChanged: {
            if (visible) {
                largeProgressBar._userHide = false
            }
        }
    }

    // Large mission download progress bar
    Rectangle {
        id: largeProgressBar
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        height: parent.height
        color: qgcPal.window
        visible: _showLargeProgress

        property bool _userHide: false
        property bool _showLargeProgress: progressBar.visible && !_userHide && qgcPal.globalTheme === QGCPalette.Light

        Connections {
            target: QGroundControl.multiVehicleManager
            function onActiveVehicleChanged(activeVehicle) { largeProgressBar._userHide = false }
        }

        Rectangle {
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: _controllerProgressPct * parent.width
            color: qgcPal.colorGreen
        }

        QGCLabel {
            anchors.centerIn: parent
            text: qsTr("Syncing Mission")
            font.pointSize: ScreenTools.largeFontPointSize
            visible: _controllerProgressPct !== 1
        }

        QGCLabel {
            anchors.centerIn: parent
            text: qsTr("Done")
            font.pointSize: ScreenTools.largeFontPointSize
            visible: _controllerProgressPct === 1
        }

        QGCLabel {
            anchors.margins: _margin
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            text: qsTr("Click anywhere to hide")

            property real _margin: ScreenTools.defaultFontPixelWidth / 2
        }

        MouseArea {
            anchors.fill: parent
            onClicked: largeProgressBar._userHide = true
        }
    }

    // Progress bar
    Connections {
        target: planMasterController.missionController

        function onProgressPctChanged(progressPct) {
            if (progressPct === 1) {
                if (_root.visible) {
                    resetProgressTimer.start()
                } else {
                    progressBar.visible = false
                }
            } else if (progressPct > 0) {
                progressBar.visible = true
            }
        }
    }

    Timer {
        id: resetProgressTimer
        interval: 3000
        onTriggered: progressBar.visible = false
    }
}
