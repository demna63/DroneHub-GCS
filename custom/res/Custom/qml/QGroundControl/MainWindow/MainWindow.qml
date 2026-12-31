import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import QtQuick.Window

import QGroundControl
import QGroundControl.Controls
import QGroundControl.FactControls
import QGroundControl.FlyView
import QGroundControl.FlightMap
import QGroundControl.PlanView
import QGroundControl.Toolbar
import QGroundControl.Viewer3D

import Custom

/// @brief Native QML top level window
/// All properties defined here are visible to all QML pages.
ApplicationWindow {
    id:         mainWindow
    visible:    true
    // The special casing for android prevents white bars from showing up on the edges of the screen with newer android versions
    flags:      Qt.Window | (ScreenTools.isAndroid ? Qt.ExpandedClientAreaHint | Qt.NoTitleBarBackgroundHint : 0)

    // Qt 6.9+ auto-sets ApplicationWindow padding to the display safe-area insets on mobile,
    // which insets our full-bleed content and leaves a blank strip along the screen edge.
    // QGC draws edge-to-edge and manages its own insets, so zero the padding.
    topPadding:    0
    bottomPadding: 0
    leftPadding:   0
    rightPadding:  0

    Component.onCompleted: {
        // Start the sequence of first run prompt(s)
        firstRunPromptManager.nextPrompt()
    }

    /// Saves main window position and size and re-opens it in the same position and size next time
    MainWindowSavedState {
        window: mainWindow
    }

    QtObject {
        id: firstRunPromptManager

        property var currentDialog:     null
        property var rgPromptIds:       QGroundControl.corePlugin.firstRunPromptsToShow()
        property int nextPromptIdIndex: 0

        function clearNextPromptSignal() {
            if (currentDialog) {
                currentDialog.closed.disconnect(nextPrompt)
            }
        }

        function nextPrompt() {
            if (nextPromptIdIndex < rgPromptIds.length) {
                var component = Qt.createComponent(QGroundControl.corePlugin.firstRunPromptResource(rgPromptIds[nextPromptIdIndex]));
                currentDialog = component.createObject(mainWindow)
                currentDialog.closed.connect(nextPrompt)
                currentDialog.open()
                nextPromptIdIndex++
            } else {
                currentDialog = null
                showPreFlightChecklistIfNeeded()
            }
        }
    }

    // Room that the slide to confirm takes under the toolbar: nothing may cover it
    readonly property var       _confirmPlate:              flyView.visible && globals.guidedControllerFlyView ? globals.guidedControllerFlyView.confirmDialog : null
    readonly property real      _confirmSpace:              _confirmPlate && _confirmPlate.visible ? _confirmPlate.height + Theme.spacingUnit : 0
    readonly property real      _topBottomMargins:          ScreenTools.defaultFontPixelHeight * 0.5

    //-------------------------------------------------------------------------
    //-- Global Scope Variables

    QtObject {
        id: globals

        readonly property var       activeVehicle:                  QGroundControl.multiVehicleManager.activeVehicle
        readonly property real      defaultTextHeight:              ScreenTools.defaultFontPixelHeight
        readonly property real      defaultTextWidth:               ScreenTools.defaultFontPixelWidth
        readonly property var       planMasterControllerFlyView:    flyView.planController
        readonly property var       guidedControllerFlyView:        flyView.guidedController

        // What the warning about the links takes under the toolbar: the cards and the slide to confirm open below it
        readonly property real      linkWarningHeight:              engineLinkWarning.visible ? engineLinkWarning.height + Theme.spacingUnit : 0

        // Application Settings: glass over the running Fly View. The source is null while the map is
        // not the main view (video, 3D); the settings then use a plain tint.
        readonly property bool      settingsOverFlyView:            flyView.visible
        readonly property var       settingsGlassSource:            flyView.visible ? (flyView.mapIsMainView ? flyView.mapView : null)
                                                                        : (planView.visible ? planView.glassMap : null)

        // Number of QGCTextField's with validation errors. Used to prevent closing panels with validation errors.
        property int                validationErrorCount:           0

        // Set to a non-empty string to block navigation with a custom reason (e.g. during calibration)
        property string             navigationBlockedReason:        ""

        // Property to manage RemoteID quick access to settings page
        property bool               commingFromRIDIndicator:        false

        // Guided action (actionGoto / actionOrbit) that takes the next tap on the Fly View map; 0 = none
        property int                mapPickAction:                  0
    }

    /// Default color palette used throughout the UI
    QGCPalette { id: qgcPal; colorGroupEnabled: true }

    //-------------------------------------------------------------------------
    //-- Actions

    signal armVehicleRequest
    signal forceArmVehicleRequest
    signal disarmVehicleRequest
    signal vtolTransitionToFwdFlightRequest
    signal vtolTransitionToMRFlightRequest
    signal showPreFlightChecklistIfNeeded
    signal preFlightChecklistRequest

    //-------------------------------------------------------------------------
    //-- Global Scope Functions

    // This function is used to prevent view switching if there are validation errors
    function allowViewSwitch(previousValidationErrorCount = 0, showErrorOnDisallow = true) {
        // Check for explicit navigation block (e.g. calibration in progress)
        if (globals.navigationBlockedReason !== "") {
            if (showErrorOnDisallow) {
                validationErrorToast.text = globals.navigationBlockedReason
                if (validationErrorToast.visible) {
                    validationErrorToast.close()
                }
                validationErrorToast.open()
            }
            return false
        }
        // Run validation on active focus control to ensure it is valid before switching views
        if (mainWindow.activeFocusControl instanceof FactTextField) {
            mainWindow.activeFocusControl._onEditingFinished()
        }
        var allowed = globals.validationErrorCount <= previousValidationErrorCount
        if (!allowed && showErrorOnDisallow) {
            validationErrorToast.text = qsTr("Please correct the invalid value before continuing")
            if (validationErrorToast.visible) {
                validationErrorToast.close()
            }
            validationErrorToast.open()
        }
        return allowed
    }

    function showPlanView() {
        // Back from Plan the pilot expects the map
        QGCViewer3DManager.setDisplayMode(QGCViewer3DManager.Map)
        flyView.visible = false
        planView.visible = true
        toolDrawer.visible = false
    }

    /// The plan on screen is neither in a file nor in the vehicle
    readonly property bool planUnsaved: planView._planMasterController.dirtyForSave &&
                                        (planView._planMasterController.dirtyForUpload || !QGroundControl.multiVehicleManager.activeVehicle)

    function showFlyView() {
        if (planView.visible && planUnsaved) {
            unsavedPlanReminder.show()
        }
        flyView.visible = true
        planView.visible = false
        toolDrawer.visible = false
    }

    function closeTool() {
        if (mainWindow.allowViewSwitch()) {
            toolDrawer.visible = false
        }
    }

    function showTool(toolTitle, toolSource, toolIcon) {
        toolDrawer.backIcon     = flyView.visible ? "/qmlimages/PaperPlane.svg" : "/qmlimages/Plan.svg"
        toolDrawer.toolTitle    = toolTitle
        toolDrawer.toolSource   = toolSource
        toolDrawer.toolIcon     = toolIcon
        toolDrawer.visible      = true
    }

    function showAnalyzeTool() {
        showTool(qsTr("Analyze Tools"), "qrc:/qml/QGroundControl/AnalyzeView/AnalyzeView.qml", "/qmlimages/Analyze.svg")
    }

    function showVehicleConfig() {
        showTool(qsTr("Vehicle Configuration"), "qrc:/qml/QGroundControl/VehicleSetup/VehicleConfigView.qml", "/qmlimages/Gears.svg")
    }

    function showVehicleConfigParametersPage() {
        showVehicleConfig()
        toolDrawerLoader.item.showParametersPanel()
    }

    function showKnownVehicleComponentConfigPage(knownVehicleComponent) {
        showVehicleConfig()
        let vehicleComponent = globals.activeVehicle.autopilotPlugin.findKnownVehicleComponent(knownVehicleComponent)
        if (vehicleComponent) {
            toolDrawerLoader.item.showVehicleComponentPanel(vehicleComponent)
        }
    }

    function showSearch() {
        searchPalette.open()
    }

    function showVehicleConfigSection(componentIndex, sectionIndex) {
        showVehicleConfig()
        if (sectionIndex >= 0) {
            toolDrawerLoader.item._setExpanded(componentIndex, true)
        }
        toolDrawerLoader.item._navigateToComponent(componentIndex, sectionIndex)
    }

    function showFirmwarePage() {
        showVehicleConfig()
        toolDrawerLoader.item.showPanel("firmware", "qrc:/qml/QGroundControl/VehicleSetup/FirmwareUpgrade.qml")
    }

    function showAnalyzePage(page) {
        showAnalyzeTool()
        toolDrawerLoader.item.showPage(page)
    }

    function showSettingsTool(settingsPage = "", section = -1) {
        showTool(qsTr("Application Settings"), "qrc:/qml/QGroundControl/Controls/AppSettings.qml", "/custom/img/DroneHubMarkWhite.svg")
        if (settingsPage !== "") {
            toolDrawerLoader.item.showSettingsPage(settingsPage, section)
        }
    }

    //-------------------------------------------------------------------------
    //-- Global simple message dialog

    function _showMessageDialogWorker(owner, dialogTitle, dialogText, buttons = Dialog.Ok, acceptFunction = null, closeFunction = null, bypassNavigationCheck = false) {
        let dialog = simpleMessageDialogComponent.createObject(owner, { title: dialogTitle, text: dialogText, buttons: buttons, acceptFunction: acceptFunction, closeFunction: closeFunction, bypassNavigationCheck: bypassNavigationCheck })
        dialog.open()
    }

    // This variant is only meant to be called by QGCApplication
    function _showMessageDialog(dialogTitle, dialogText) {
        _showMessageDialogWorker(mainWindow, dialogTitle, dialogText)
    }

    // This variant is only meant to be called by QGCApplication. Ok reboots the active vehicle.
    function _showRebootVehicleDialog(dialogTitle, dialogText) {
        _showMessageDialogWorker(mainWindow, dialogTitle,
                                 dialogText + " " + qsTr("Click Ok to reboot the vehicle now."),
                                 Dialog.Ok | Dialog.Cancel,
                                 function() {
                                     const activeVehicle = QGroundControl.multiVehicleManager.activeVehicle
                                     if (activeVehicle) {
                                         activeVehicle.rebootVehicle()
                                     }
                                 })
    }

    Connections {
        target: QGroundControl

        function onShowMessageDialogRequested(owner, title, text, buttons, acceptFunction, closeFunction) {
            _showMessageDialogWorker(owner, title, text, buttons, acceptFunction, closeFunction)
        }
    }

    Component {
        id: simpleMessageDialogComponent

        QGCSimpleMessageDialog {
        }
    }

    property bool _forceClose: false
    property bool suppressCriticalVehicleMessages: false
    // DroneHub: messages that a page has asked the vehicle for itself, as "Scripting: stopped" and "Scripting: restarted"
    // after its own order to restart the scripts. Each is not shown as an error of the vehicle once, and only for a time.
    // `then` ({ pattern, msecs }) is a message that follows the first: its time begins when the first one has come, because
    // only the vehicle knows when that is (ArduPilot sees the order to stop only when its next script is due)
    property var    _expectedVehicleMessages:       []      ///< { pattern, until, then }, each for one message
    function expectVehicleMessage(pattern, msecs, then) {
        const now = Date.now()
        const still = _expectedVehicleMessages.filter(function(expected) { return expected.until > now })
        still.push({ "pattern": pattern, "until": now + msecs, "then": then })
        _expectedVehicleMessages = still
    }
    /// true: a page has asked for it, and it is not expected a second time
    function _vehicleMessageExpected(message) {
        const now = Date.now()
        for (let i = 0; i < _expectedVehicleMessages.length; i++) {
            const expected = _expectedVehicleMessages[i]
            if (expected.until > now && expected.pattern.test(message)) {
                const left = _expectedVehicleMessages.slice()
                left.splice(i, 1)
                _expectedVehicleMessages = left
                if (expected.then) {
                    expectVehicleMessage(expected.then.pattern, expected.then.msecs)
                }
                return true
            }
        }
        return false
    }

    function finishCloseProcess() {
        _forceClose = true
        // For some reason on the Qml side Qt doesn't automatically disconnect a signal when an object is destroyed.
        // So we have to do it ourselves otherwise the signal flows through on app shutdown to an object which no longer exists.
        firstRunPromptManager.clearNextPromptSignal()
        QGroundControl.linkManager.shutdown()
        QGroundControl.videoManager.stopVideo();
        mainWindow.close()
    }

    // Check for things which should prevent the app from closing
    //  Returns true if it is OK to close
    readonly property int _skipUnsavedMissionCheckMask: 0x01
    readonly property int _skipPendingParameterWritesCheckMask: 0x02
    readonly property int _skipActiveConnectionsCheckMask: 0x04
    property int _closeChecksToSkip: 0
    property bool _reentrantCloseGuard: false
    function performCloseChecks() {
        if (!(_closeChecksToSkip & _skipUnsavedMissionCheckMask) && !checkForUnsavedMission()) {
            return false
        }
        if (!(_closeChecksToSkip & _skipPendingParameterWritesCheckMask) && !checkForPendingParameterWrites()) {
            return false
        }
        if (!(_closeChecksToSkip & _skipActiveConnectionsCheckMask) && !checkForActiveConnections()) {
            return false
        }
        finishCloseProcess()
        return true
    }

    function checkForUnsavedMission() {
        // Only warn when edits are neither saved to disk nor uploaded to the vehicle.
        // If either happened the edits are recoverable, so closing loses nothing.
        // With no active vehicle an upload can't have happened, so treat the plan as
        // not uploaded regardless of dirtyForUpload.
        if (planUnsaved) {
            let accepted = false
            _reentrantCloseGuard = true
            _showMessageDialogWorker(mainWindow, qsTr("Unsaved Mission"),
                              qsTr("You have a mission edit in progress which has not been saved/uploaded. If you close you will lose changes. Are you sure you want to close?"),
                              Dialog.Yes | Dialog.No,
                              function() { accepted = true; _closeChecksToSkip |= _skipUnsavedMissionCheckMask; performCloseChecks() },
                              function() { if (!accepted) _reentrantCloseGuard = false },
                              true /* bypassNavigationCheck */)
            return false
        } else {
            return true
        }
    }

    function checkForPendingParameterWrites() {
        for (var index=0; index<QGroundControl.multiVehicleManager.vehicles.count; index++) {
            if (QGroundControl.multiVehicleManager.vehicles.get(index).parameterManager.pendingWrites) {
                let accepted = false
                _reentrantCloseGuard = true
                _showMessageDialogWorker(mainWindow, qsTr("Pending Parameter Updates"),
                    qsTr("You have pending parameter updates to a vehicle. If you close you will lose changes. Are you sure you want to close?"),
                    Dialog.Yes | Dialog.No,
                    function() { accepted = true; _closeChecksToSkip |= _skipPendingParameterWritesCheckMask; performCloseChecks() },
                    function() { if (!accepted) _reentrantCloseGuard = false },
                    true /* bypassNavigationCheck */)
                return false
            }
        }
        return true
    }

    function checkForActiveConnections() {
        if (QGroundControl.multiVehicleManager.activeVehicle) {
            let accepted = false
            _reentrantCloseGuard = true
            _showMessageDialogWorker(mainWindow, qsTr("Active Vehicle Connections"),
                qsTr("There are still active connections to vehicles. Are you sure you want to exit?"),
                Dialog.Yes | Dialog.No,
                function() { accepted = true; _closeChecksToSkip |= _skipActiveConnectionsCheckMask; performCloseChecks() },
                function() { if (!accepted) _reentrantCloseGuard = false },
                true /* bypassNavigationCheck */)
            return false
        } else {
            return true
        }
    }

    onClosing: (close) => {
        if (!_forceClose) {
            if (_reentrantCloseGuard) {
                close.accepted = false
                return
            }
            _closeChecksToSkip = 0
            close.accepted = performCloseChecks()
        }
    }

    background: Rectangle {
        anchors.fill:   parent
        color:          QGroundControl.globalPalette.window
    }

    FlyView {
        id:                     flyView
        objectName:             "mainView_fly"
        anchors.fill:           parent
        settingsOpen:           toolDrawer.visible
        settingsInset:          toolDrawer.visible && toolDrawer.overlay && toolDrawerLoader.item ? toolDrawerLoader.item.sideInset : 0
    }

    PlanView {
        id:             planView
        objectName:     "mainView_plan"
        anchors.fill:   parent
        visible:        false
    }

    footer: LogReplayStatusBar {
        visible: QGroundControl.settingsManager.flyViewSettings.showLogReplayStatusBar.rawValue
    }

    MessageDialog {
        id:                 showTouchAreasNotification
        title:              qsTr("Debug Touch Areas")
        text:               qsTr("Touch Area display toggled")
        buttons:            MessageDialog.Ok
    }

    MessageDialog {
        id:                 advancedModeOnConfirmation
        title:              qsTr("Advanced Mode")
        text:               QGroundControl.corePlugin.showAdvancedUIMessage
        buttons:            MessageDialog.Yes | MessageDialog.No
        onButtonClicked: function (button, role) {
            if (button === MessageDialog.Yes) {
                QGroundControl.corePlugin.showAdvancedUI = true
            }
        }
    }

    MessageDialog {
        id:                 advancedModeOffConfirmation
        title:              qsTr("Advanced Mode")
        text:               qsTr("Turn off Advanced Mode?")
        buttons:            MessageDialog.Yes | MessageDialog.No
        onButtonClicked: function (button, role) {
            if (button === MessageDialog.Yes) {
                QGroundControl.corePlugin.showAdvancedUI = false
            }
        }
    }

    function showToolSelectDialog() {
        if (mainWindow.allowViewSwitch()) {
            mainWindow.showIndicatorDrawer(toolSelectComponent, null)
        }
    }

    // Toast notification shown when a view switch is blocked by a validation error
    ToolTip {
        id:             validationErrorToast
        x:              (mainWindow.width - width) / 2
        y:              mainWindow.height - height - ScreenTools.defaultFontPixelHeight * 3
        timeout:        3000
        closePolicy:    Popup.NoAutoClose
        text:           qsTr("Please correct the invalid value before continuing")

        background: Rectangle {
            color:  qgcPal.alertBackground
            radius: ScreenTools.defaultFontPixelWidth / 2
        }

        contentItem: QGCLabel {
            text:   validationErrorToast.text
            color:  qgcPal.alertText
        }
    }

    Component {
        id: toolSelectComponent

        SelectViewDropdown {
        }
    }

    Rectangle {
        id:             toolDrawer
        objectName:     "mainView_toolDrawer"
        anchors.fill:   parent
        visible:        false
        color:          flyView.visible ? (overlay ? "transparent" : "#66070B0C") : Theme.bgBase

        // Application Settings bring their own header and sit on glass over the Fly View
        readonly property bool overlay: toolSource.toString().endsWith("/AppSettings.qml")

        property var backIcon
        property string toolTitle
        property alias toolSource:  toolDrawerLoader.source
        property var toolIcon

        onVisibleChanged: {
            if (!toolDrawer.visible) {
                toolDrawerLoader.source = ""
            }
        }

        // This need to block click event leakage to underlying map.
        DeadMouseArea {
            anchors.fill: parent
        }

        // The map darkens towards the top, so the title reads over a light street map too
        Rectangle {
            width:      parent.width
            height:     ScreenTools.defaultFontPixelHeight * 7
            visible:    !toolDrawer.overlay && flyView.visible
            gradient: Gradient {
                GradientStop { position: 0.0;  color: Theme.toolbarScrimTop }
                GradientStop { position: 1.0;  color: "transparent" }
            }
        }

        Rectangle {
            id:             toolDrawerToolbar
            anchors.left:   parent.left
            anchors.right:  parent.right
            anchors.top:    parent.top
            height:         toolDrawer.overlay ? 0 : Math.round(ScreenTools.defaultFontPixelHeight * 3.6)
            visible:        !toolDrawer.overlay
            color:          qgcPal.toolbarBackground

            Rectangle {
                id:                     toolDrawerBackButton
                objectName:             "toolbar_exitTool"
                anchors.left:           parent.left
                anchors.leftMargin:     Math.round(ScreenTools.defaultFontPixelHeight * 1.25)
                anchors.verticalCenter: parent.verticalCenter
                height:                 Math.round(ScreenTools.defaultFontPixelHeight * 2.5)
                width:                  backButtonLayout.width + ScreenTools.defaultFontPixelHeight * 2.2
                radius:                 height / 2
                color:                  backMouseArea.containsMouse ? Theme.bgElevated : Theme.glassSheetBottom
                border.width:           1
                border.color:           Theme.glassEdge
                Behavior on color        { ColorAnimation { duration: 150 } }
                Behavior on border.color { ColorAnimation { duration: 150 } }

                Row {
                    id:                 backButtonLayout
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
                        text:                   flyView.visible ? qsTr("Fly") : qsTr("Plan")
                        color:                  Theme.textPrimary
                        font.family:            Theme.fontFamilyUi
                        font.pointSize:         ScreenTools.defaultFontPointSize * 1.25
                        font.weight:            Font.Medium
                    }
                }

                QGCMouseArea {
                    id:             backMouseArea
                    anchors.fill:   parent
                    hoverEnabled:   true
                    cursorShape:    Qt.PointingHandCursor
                    onClicked:      mainWindow.closeTool()
                }
            }

            QGCLabel {
                anchors.left:           toolDrawerBackButton.right
                anchors.leftMargin:     Math.round(ScreenTools.defaultFontPixelHeight * 1.1)
                anchors.verticalCenter: parent.verticalCenter
                text:                   toolDrawer.toolTitle
                color:                  Theme.textPrimary
                font.family:            Theme.fontFamilyUi
                font.pointSize:         ScreenTools.defaultFontPointSize * 1.5
                font.weight:            Font.DemiBold
            }

            SearchButton {
                anchors.right:          parent.right
                anchors.rightMargin:    toolDrawerBackButton.anchors.leftMargin
                anchors.verticalCenter: parent.verticalCenter
                height:                 toolDrawerBackButton.height
                showLabel:              mainWindow.width > ScreenTools.defaultFontPixelHeight * 60
            }
        }

        Loader {
            id:             toolDrawerLoader
            anchors.left:   parent.left
            anchors.right:  parent.right
            anchors.top:    toolDrawerToolbar.bottom
            anchors.bottom: parent.bottom
        }
    }

    //-------------------------------------------------------------------------
    //-- DroneHub: one search for vehicle parameters, functions and app settings

    Shortcut {
        sequence:       "Ctrl+K"    // Cmd+K on macOS
        context:        Qt.ApplicationShortcut
        onActivated:    searchPalette.opened ? searchPalette.close() : searchPalette.open()
    }

    SearchPalette { id: searchPalette }

    component ReminderPill: AbstractButton {
        id:                         pill
        z:                          QGroundControl.zOrderTopMost
        anchors.horizontalCenter:   parent.horizontalCenter
        height:                     Math.round(ScreenTools.defaultFontPixelHeight * 2.4)
        width:                      pillText.implicitWidth + ScreenTools.defaultFontPixelHeight * 2
        Accessible.name:            text

        background: Rectangle {
            radius:         height / 2
            color:          Theme.toastFill
            border.width:   1
            border.color:   Theme.telemetryAccent
        }
        contentItem: Text {
            id:                     pillText
            text:                   pill.text
            textFormat:             Text.PlainText
            color:                  Theme.textPrimary
            horizontalAlignment:    Text.AlignHCenter
            verticalAlignment:      Text.AlignVCenter
            font.family:            Theme.fontFamilyUi
            font.pixelSize:         Math.round(ScreenTools.defaultFontPixelHeight * 0.88)
            font.weight:            Font.Medium
        }
    }

    // Parameter changes that were staged and left: nothing is in the vehicle yet
    ReminderPill {
        id:         stagedReminder
        readonly property var stage: QGroundControl.corePlugin.stagedParameters
        y:          ScreenTools.toolbarHeight + ScreenTools.defaultFontPixelHeight * 0.5 + mainWindow._confirmSpace
        visible:    stage.count > 0 && Theme.stagedBars === 0 && !planDraftCard.opened && !toolDrawer.visible
        text:       stage.suggestedCount > 0 ? qsTr("Claude suggests parameter changes: %1").arg(stage.suggestedCount)
                                             : qsTr("Changes not written to the vehicle: %1").arg(stage.count)
        onClicked:  mainWindow.showSearch()
    }

    // On the way from Plan to Fly; the dot on the Plan button stays after it
    ReminderPill {
        id:         unsavedPlanReminder
        y:          stagedReminder.y + (stagedReminder.visible ? stagedReminder.height + Theme.spacingUnit : 0)
        visible:    _shown && flyView.visible && mainWindow.planUnsaved && !toolDrawer.visible
        text:       qsTr("The plan is not saved or uploaded: go back to Plan")
        onClicked: {
            if (mainWindow.allowViewSwitch()) {
                mainWindow.showPlanView()
            }
        }
        property bool _shown: false
        function show() {
            _shown = true
            unsavedPlanTimer.restart()
        }
        Timer {
            id:             unsavedPlanTimer
            interval:       8000
            onTriggered:    unsavedPlanReminder._shown = false
        }
    }

    // Mission drafted by Claude: goes to Plan View only when the user opens it
    ReminderPill {
        y:          unsavedPlanReminder.y + (unsavedPlanReminder.visible ? unsavedPlanReminder.height + Theme.spacingUnit : 0)
        visible:    QGroundControl.corePlugin.planDraft.available && !planDraftCard.opened && !searchPalette.opened && !toolDrawer.visible
        text:       qsTr("Claude drafted a mission")
        onClicked: {
            if (mainWindow.allowViewSwitch()) {
                planDraftCard.open()
            }
        }
    }

    EngineLinkWarning {
        id:                         engineLinkWarning
        y:                          Math.round(ScreenTools.toolbarHeight + Theme.spacingUnit)
        z:                          QGroundControl.zOrderTopMost
        anchors.horizontalCenter:   parent.horizontalCenter
    }
    BatteryAlertCard { }
    LostVehicleCard { }
    EngineArmCard { }

    PlanDraftCard {
        id:             planDraftCard
        planController: planView._planMasterController
        onLoaded:       mainWindow.showPlanView()
    }

    //-------------------------------------------------------------------------
    //-- DroneHub: MAVLink action slide-to-confirm
    // Owned here (not by FlyViewAdditionalActionsPanel) because the panel lives inside a
    // drop-down that is destroyed as soon as it hides — creating the dialog from the panel's
    // Component then fails with "Cannot create a component in an invalid context".

    Component {
        id: dronehubMavlinkActionConfirmComponent
        MavlinkActionConfirm { }
    }

    function showMavlinkActionConfirm(mavlinkAction, vehicle) {
        const dialog = dronehubMavlinkActionConfirmComponent.createObject(mainWindow, {
            mavlinkAction: mavlinkAction,
            vehicle:       vehicle
        })
        if (dialog) {
            dialog.open()
        }
    }

    //-------------------------------------------------------------------------
    //-- Critical Vehicle Message Popup

    function showCriticalVehicleMessage(message) {
        if (suppressCriticalVehicleMessages) {
            return
        }
        if (_vehicleMessageExpected(message)) {
            return
        }
        if (criticalVehicleMessagePopup.visible || QGroundControl.videoManager.fullScreen) {
            // We received additional warning message while an older warning message was still displayed.
            // When the user close the older one drop the message indicator tool so they can see the rest of them.
            criticalVehicleMessagePopup.additionalCriticalMessagesReceived = true
        } else {
            criticalVehicleMessagePopup.criticalVehicleMessage      = message
            criticalVehicleMessagePopup.additionalCriticalMessagesReceived = false
            criticalVehicleMessagePopup.open()
        }
    }

    // No focus and no Escape handler: either would steal keys from whatever the user is typing in.
    Popup {
        id:                 criticalVehicleMessagePopup
        objectName:         "criticalVehicleMessage_popup"
        y:                  ScreenTools.toolbarHeight + ScreenTools.defaultFontPixelHeight + mainWindow._confirmSpace
        x:                  Math.round((mainWindow.width - width) * 0.5)
        width:              mainWindow.width  * 0.55
        height:             criticalVehicleMessageText.contentHeight + ScreenTools.defaultFontPixelHeight * 2
        modal:              false
        closePolicy:        Popup.CloseOnPressOutside

        property alias  criticalVehicleMessage:             criticalVehicleMessageText.text
        property bool   additionalCriticalMessagesReceived: false

        function acknowledge() {
            close()
            if (additionalCriticalMessagesReceived) {
                additionalCriticalMessagesReceived = false
                flyView.dropMainStatusIndicatorTool()
            } else if (QGroundControl.multiVehicleManager.activeVehicle) {
                QGroundControl.multiVehicleManager.activeVehicle.resetErrorLevelMessages()
            }
        }

        background: Rectangle {
            anchors.fill:   parent
            color:          Theme.toastFill
            radius:         Theme.toastRadius
            border.color:   Theme.toastDangerBorder
            border.width:   1

            Rectangle {
                anchors.horizontalCenter:   parent.horizontalCenter
                anchors.top:                parent.top
                anchors.topMargin:          -(height / 2)
                color:                      Theme.bgElevated
                radius:                     Theme.radiusSm
                border.color:               Theme.toastDangerBorder
                border.width:               1
                width:                      vehicleWarningLabel.contentWidth + _margins
                height:                     vehicleWarningLabel.contentHeight + _margins

                property real _margins: ScreenTools.defaultFontPixelHeight * 0.25

                QGCLabel {
                    id:                 vehicleWarningLabel
                    anchors.centerIn:   parent
                    text:               qsTr("Vehicle Error")
                    font.family:        Theme.fontFamily
                    font.pointSize:     ScreenTools.smallFontPointSize
                    color:              Theme.danger
                }
            }

            Rectangle {
                id:                         additionalErrorsIndicator
                anchors.horizontalCenter:   parent.horizontalCenter
                anchors.bottom:             parent.bottom
                anchors.bottomMargin:       -(height / 2)
                color:                      Theme.bgElevated
                radius:                     Theme.radiusSm
                border.color:               Theme.toastDangerBorder
                border.width:               1
                width:                      additionalErrorsLabel.contentWidth + _margins
                height:                     additionalErrorsLabel.contentHeight + _margins
                visible:                    criticalVehicleMessagePopup.additionalCriticalMessagesReceived

                property real _margins: ScreenTools.defaultFontPixelHeight * 0.25

                QGCLabel {
                    id:                 additionalErrorsLabel
                    anchors.centerIn:   parent
                    text:               qsTr("Additional errors received")
                    font.family:        Theme.fontFamily
                    font.pointSize:     ScreenTools.smallFontPointSize
                    color:              Theme.textSecondary
                }
            }
        }

        QGCLabel {
            id:                 criticalVehicleMessageText
            objectName:         "criticalVehicleMessage_text"
            width:              criticalVehicleMessagePopup.width - ScreenTools.defaultFontPixelHeight
            anchors.centerIn:   parent
            wrapMode:           Text.WordWrap
            font.family:        Theme.fontFamily
            color:              Theme.textPrimary
            textFormat:         TextEdit.RichText
        }

        MouseArea {
            anchors.fill: parent
            onClicked: criticalVehicleMessagePopup.acknowledge()
        }
    }

    //-------------------------------------------------------------------------
    //-- Indicator Drawer

    function showIndicatorDrawer(drawerComponent, indicatorItem) {
        indicatorDrawer.sourceComponent = drawerComponent
        indicatorDrawer.indicatorItem = indicatorItem
        indicatorDrawer.open()
    }

    function closeIndicatorDrawer() {
        indicatorDrawer.close()
    }

    Popup {
        id:             indicatorDrawer
        x:              calcXPosition()
        y:              ScreenTools.toolbarHeight + _margins
        leftInset:      0
        rightInset:     0
        topInset:       0
        bottomInset:    0
        padding:        _margins * 2
        visible:        false
        modal:          true
        focus:          true
        closePolicy:    Popup.CloseOnEscape | Popup.CloseOnPressOutside

        property var sourceComponent
        property var indicatorItem

        property bool _expanded:    false
        property real _margins:     ScreenTools.defaultFontPixelHeight / 4

        function calcXPosition() {
            if (indicatorItem) {
                var xCenter = indicatorItem.mapToItem(mainWindow.contentItem, indicatorItem.width / 2, 0).x
                const right = mainWindow.contentItem.width - contentItem.implicitWidth - _margins - (indicatorDrawer.padding * 2) - (ScreenTools.defaultFontPixelHeight / 2)
                // Beside the open tool strip, not over it, as long as the window has room for that
                const strip = flyView.visible && Theme.flyToolStripRight > 0 ? Theme.flyToolStripRight + _margins * 2 : 0
                return Math.max(strip <= right ? strip : 0, _margins, Math.min(xCenter - (contentItem.implicitWidth / 2), right))
            } else {
                return _margins
            }
        }

        onOpened: {
            _expanded                               = false;
            indicatorDrawerLoader.sourceComponent   = indicatorDrawer.sourceComponent
        }
        onClosed: {
            _expanded                               = false
            indicatorItem                           = undefined
            indicatorDrawerLoader.sourceComponent   = undefined
        }

        background: Item {
            Rectangle {
                id:             backgroundRect
                anchors.fill:   parent
                color:          Theme.toastFill
                radius:         Theme.toastRadius
                opacity:        1.0
                border.width:   1
                border.color:   Theme.toastBorder
            }

            Rectangle {
                objectName:                 "indicatorDrawerExpandButton"
                anchors.horizontalCenter:   backgroundRect.right
                anchors.verticalCenter:     backgroundRect.top
                width:                      ScreenTools.largeFontPixelHeight
                height:                     width
                radius:                     width / 2
                color:                      Theme.bgElevated
                border.color:               Theme.toastBorder
                border.width:               1
                visible:                    indicatorDrawerLoader.item && indicatorDrawerLoader.item._showExpand && !indicatorDrawer._expanded

                QGCLabel {
                    anchors.centerIn:   parent
                    text:               ">"
                    font.family:        Theme.fontFamily
                    color:              Theme.textPrimary
                }  

                QGCMouseArea {
                    fillItem: parent
                    onClicked: indicatorDrawer._expanded = true
                }
            }
        }

        contentItem: QGCFlickable {
            id:             indicatorDrawerLoaderFlickable
            implicitWidth:  Math.min(mainWindow.contentItem.width - (2 * indicatorDrawer._margins) - (indicatorDrawer.padding * 2), indicatorDrawerLoader.width)
            implicitHeight: Math.min(mainWindow.contentItem.height - ScreenTools.toolbarHeight - (2 * indicatorDrawer._margins) - (indicatorDrawer.padding * 2), indicatorDrawerLoader.height)
            contentWidth:   indicatorDrawerLoader.width
            contentHeight:  indicatorDrawerLoader.height

            Loader {
                id:         indicatorDrawerLoader
                objectName: "indicatorDrawerLoader"

                Binding {
                    target:     indicatorDrawerLoader.item
                    property:   "expanded"
                    value:      indicatorDrawer._expanded
                }

                Binding {
                    target:     indicatorDrawerLoader.item
                    property:   "drawer"
                    value:      indicatorDrawer
                }
            }
        }
    }

    // Analyze page items (both in-panel and popped-out windows) are created with mainWindow as their
    // QObject parent so their lifetime is not tied to AnalyzeView. This lets a popped-out window
    // survive AnalyzeView being unloaded from the tool drawer.

    // Tracks the analyze page item currently shown inside AnalyzeView's panel (not popped out).
    // null when no page is loaded or the item has been handed off to a popup window.
    property var _inPanelAnalyzePage: null

    // Called by AnalyzeView.Component.onDestruction to destroy the in-panel item while
    // panelContainer is still alive.
    function destroyInPanelAnalyzePage() {
        if (_inPanelAnalyzePage) {
            _inPanelAnalyzePage.destroy()
            _inPanelAnalyzePage = null
        }
    }

    // Called by AnalyzeView to create an analyze page item owned by mainWindow.
    // The caller sets the visual parent to panelContainer after creation.
    function createAnalyzePage(source) {
        if (_inPanelAnalyzePage) {
            _inPanelAnalyzePage.destroy()
            _inPanelAnalyzePage = null
        }
        var component = Qt.createComponent(source)
        if (component.status !== Component.Ready) {
            console.warn("createAnalyzePage failed source:", source, "errorString:", component.errorString())
            return null
        }
        _inPanelAnalyzePage = component.createObject(mainWindow)
        return _inPanelAnalyzePage
    }

    // Called by AnalyzeView when the in-panel item is handed off to a popup window.
    // Clears _inPanelAnalyzePage so destroyInPanelAnalyzePage() does not destroy it
    // when AnalyzeView is torn down.
    function analyzePageMovedToPopup() {
        _inPanelAnalyzePage = null
    }

    function createWindowedAnalyzePage(title, source, requiresVehicle, existingItem) {
        var windowedPage = windowedAnalyzePage.createObject(mainWindow)
        windowedPage.title = title
        windowedPage.requiresVehicle = requiresVehicle
        if (existingItem) {
            windowedPage.adoptItem(existingItem)
        } else {
            windowedPage.source = source
        }
        windowedPage.visible = true
    }

    Component {
        id: windowedAnalyzePage

        Window {
            width:      ScreenTools.defaultFontPixelWidth  * 100
            height:     ScreenTools.defaultFontPixelHeight * 40
            visible:    false

            property alias source: loader.source
            property bool requiresVehicle: false

            function adoptItem(item) {
                loader.visible = false
                loader.source = ""
                item.parent = contentRect
                item.anchors.fill = contentRect
                item.popped = true
                item.visible = true
            }

            Connections {
                target: QGroundControl.multiVehicleManager
                function onActiveVehicleChanged() {
                    if (requiresVehicle) {
                        close()
                    }
                }
            }

            Rectangle {
                id:             contentRect
                color:          QGroundControl.globalPalette.window
                anchors.fill:   parent

                Loader {
                    id:             loader
                    anchors.fill:   parent
                    onLoaded:       item.popped = true
                }
            }

            onClosing: {
                visible = false
                // Destroy any reparented children (not owned by loader)
                for (var i = contentRect.children.length - 1; i >= 0; i--) {
                    var child = contentRect.children[i]
                    if (child !== loader) {
                        child.destroy()
                    }
                }
                source = ""
                Qt.callLater(destroy)
            }
        }
    }
}
