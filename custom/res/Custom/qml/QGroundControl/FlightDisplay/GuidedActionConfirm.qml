/****************************************************************************
 * DroneHub GCS — guided action confirm (slide-to-confirm).
 *
 * DroneHub shows it as a glass plate under the toolbar (FlyViewToolBar), not inside it like
 * QGC 5.1: what is about to happen, the slide, and cancel. Property API unchanged (guidedController /
 * guidedValueSlider / title / message / action ...) except messageDisplay, which the plate replaces.
 * The deliberate slide-or-hold-space stays instead of the stock QGCDelayButton.
 ****************************************************************************/

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

import Custom
import QGroundControl.FlyView

Item {
    id:         control
    objectName: "guidedActionConfirm"
    height:     Math.round(Math.max((compact ? 52 : 72) * _k, textColumn.implicitHeight + 14 * _k))
    visible:    false

    /// Phone or short window: one line of text, smaller controls
    property bool   compact:            false
    property var    guidedController
    property var    guidedValueSlider
    property string title
    property string message
    property int    action
    property var    actionData
    property bool   hideTrigger:        false
    property var    mapIndicator
    property alias  optionText:         optionCheckBox.text
    property alias  optionChecked:      optionCheckBox.checked

    readonly property real _k:      ScreenTools.defaultFontPixelHeight / 16
    property bool _emergencyAction: action === guidedController.actionEmergencyStop

    /// Why this must not start now; the slide stays locked
    readonly property string _blocked: guidedController.startsFlight(action) ? guidedController.batteryBlockText : ""
    /// The battery is low, but the pilot may go on
    readonly property string _batteryWarning: {
        const watch = QGroundControl.corePlugin.batteryWatch
        return watch.stage > 0 && (guidedController.startsFlight(action) || action === guidedController.actionContinueMission
                                   || action === guidedController.actionForceArm) ? watch.title : ""
    }
    /// The geofence is not the one of the app any more. Only said: the slide works, arming never waits for the check
    readonly property bool _startsFlight: guidedController.startsFlight(action) || action === guidedController.actionForceArm
    readonly property string _fenceWarning: {
        const check = QGroundControl.corePlugin.fenceCheck
        return !_startsFlight ? "" : check.warning !== "" ? check.warning
                                  : check.failed ? qsTr("The geofence in the vehicle could not be checked") : ""
    }
    /// The last upload brought only a part of the plan to the vehicle. Only said, like the one about the geofence
    readonly property string _planWarning: (_startsFlight || action === guidedController.actionContinueMission) && guidedController._activeVehicle
                                           ? guidedController._activeVehicle.planWarning : ""
    readonly property bool _warned: _batteryWarning !== "" || _fenceWarning !== "" || _planWarning !== ""
    readonly property bool _alarm: _emergencyAction || _blocked !== "" || _warned

    /// Return also says how far it is. No time: QGC works it out from the momentary speed.
    readonly property string _detail: {
        if (_blocked !== "") {
            return _blocked
        }
        if (_warned) {
            return [_batteryWarning, _planWarning, _fenceWarning].filter(text => text !== "").join("\n")
        }
        const distance = guidedController._activeVehicle ? guidedController._activeVehicle.distanceToHome : null
        return action === guidedController.actionRTL && distance && !isNaN(distance.rawValue)
                ? distance.valueString + " " + distance.units + " · " + message : message
    }

    readonly property string _slideHint: ScreenTools.isMobile
                                            ? qsTr("Slide to confirm")
                                            : qsTr("Slide or hold spacebar")

    Component.onCompleted: guidedController.confirmDialog = this

    onHideTriggerChanged: {
        if (hideTrigger) {
            confirmCancelled()
        }
    }

    // The toolbar is not part of the active focus chain: a plain `focus: true` never yields
    // activeFocus, and the spacebar hold-to-confirm (SliderSwitch) would do nothing.
    onVisibleChanged: {
        if (visible) {
            if (_startsFlight) {
                QGroundControl.corePlugin.fenceCheck.checkBeforeArm()
            }
            slider.forceActiveFocus()
        }
    }

    function show(immediate) {
        if (immediate) {
            _reallyShow()
        } else {
            // We delay showing the confirmation for a small amount in order for any other state
            // changes to propogate through the system. This way only the final state shows up.
            visibleTimer.restart()
        }
    }

    function reset() {
        visible = false
        guidedValueSlider.visible = false
        hideTrigger = false
        visibleTimer.stop()
    }

    // Cancel the current pending action and notify its map indicator.
    // Pass incomingIndicator when superseding one action with another (e.g. from confirmAction):
    // if the old and new indicator are the same object, actionCancelled() is intentionally skipped
    // so that a show() call made before confirmAction() is not undone (e.g. goto -> goto).
    // Omit incomingIndicator (or pass undefined) for explicit user cancellation via the X button
    // or auto-hide trigger, where the indicator must always be notified.
    function confirmCancelled(incomingIndicator) {
        reset()
        if (mapIndicator && mapIndicator !== incomingIndicator) {
            mapIndicator.actionCancelled()
        }
        mapIndicator = undefined
    }

    function _reallyShow() {
        visible = true
    }

    function _executeConfirmedAction() {
        if (_blocked !== "") {
            return
        }
        control.visible = false
        var sliderOutputValue = 0
        if (guidedValueSlider.visible) {
            sliderOutputValue = guidedValueSlider.getOutputValue()
            guidedValueSlider.visible = false
        }
        hideTrigger = false
        let success = guidedController.executeAction(control.action, control.actionData, sliderOutputValue, control.optionChecked)
        if (mapIndicator) {
            if (success) {
                mapIndicator.actionConfirmed()
            } else {
                mapIndicator.actionCancelled()
            }
            mapIndicator = undefined
        }
    }

    Timer {
        id:             visibleTimer
        interval:       1000
        repeat:         false
        onTriggered:    _reallyShow()
    }

    GlassPanel {
        anchors.fill:   parent
        z:              -1
        cornerRadius:   Math.min(26 * control._k, height / 2)
        sheet:          true
        source:         globals.settingsGlassSource
        live:           control.visible
        trackedItems:   [control]
    }

    // The map underneath must not take taps that miss the slide
    MouseArea { anchors.fill: parent }

    RowLayout {
        id:                     mainLayout
        anchors.fill:           parent
        anchors.leftMargin:     (control.compact ? 16 : 24) * control._k
        anchors.rightMargin:    (control.compact ? 5 : 11) * control._k
        spacing:                12 * control._k

        // Plain items with a fixed width: wrapped text inside nested layouts ends in a polish loop
        Item {
            Layout.preferredWidth:  (control._alarm ? 260 : control.compact ? 104 : 220) * control._k
            Layout.fillHeight:      true

            Column {
                id:                     textColumn
                anchors.verticalCenter: parent.verticalCenter
                width:                  parent.width
                spacing:                1

                Text {
                    width:              parent.width
                    text:               control.title
                    color:              control._emergencyAction ? Theme.danger : Theme.textPrimary
                    font.family:        Theme.fontFamilyUi
                    font.pixelSize:     (control.compact ? 14 : 16) * control._k
                    font.weight:        Font.DemiBold
                    wrapMode:           Text.WordWrap
                    maximumLineCount:   2
                    elide:              Text.ElideRight
                }
                Text {
                    width:              parent.width
                    // The warning of the emergency stop is never cut off or left out
                    visible:            text !== "" && (!control.compact || control._alarm)
                    text:               control._detail
                    color:              control._blocked !== "" || control._warned ? Theme.danger : Theme.textSecondary
                    font.family:        Theme.fontFamilyUi
                    font.pixelSize:     13 * control._k
                    wrapMode:           Text.WordWrap
                    maximumLineCount:   control._alarm ? 8 : 2
                    elide:              Text.ElideRight
                }
            }
        }

        SliderSwitch {
            id:                     slider
            Layout.alignment:       Qt.AlignVCenter
            Layout.fillWidth:       true
            Layout.preferredHeight: trackHeight
            trackHeight:            (control.compact ? 42 : 50) * control._k
            danger:                 control._emergencyAction
            enabled:                control._blocked === ""
            opacity:                enabled ? 1 : 0.4
            trackText:              control._blocked !== "" ? qsTr("Blocked") : control._slideHint
            onAccept:               control._executeConfirmedAction()
        }

        QGCCheckBox {
            id:                 optionCheckBox
            visible:            text !== ""
        }

        // Cancelling has to be easy to hit in the field
        Rectangle {
            id:                     closeButton
            Layout.alignment:       Qt.AlignVCenter
            Layout.preferredWidth:  Math.max(ScreenTools.minTouchPixels * (control.compact ? 0.9 : 1), slider.trackHeight)
            Layout.preferredHeight: slider.trackHeight
            radius:                 height / 2
            color:                  Qt.rgba(1, 1, 1, closeMouse.containsMouse ? 0.20 : 0.10)
            border.width:           activeFocus ? 2 : 0
            border.color:           Theme.telemetryAccent
            activeFocusOnTab:       true
            Keys.onReturnPressed:   confirmCancelled()
            Keys.onEnterPressed:    confirmCancelled()
            Accessible.role:        Accessible.Button
            Accessible.name:        qsTr("Cancel")
            Accessible.onPressAction: confirmCancelled()

            QGCColoredImage {
                anchors.centerIn:   parent
                width:              height
                height:             14 * control._k
                sourceSize.height:  height
                source:             "/res/XDelete.svg"
                fillMode:           Image.PreserveAspectFit
                color:              Theme.textPrimary
            }

            MouseArea {
                id:             closeMouse
                anchors.fill:   parent
                hoverEnabled:   true
                cursorShape:    Qt.PointingHandCursor
                onClicked:      confirmCancelled()
            }
        }
    }
}
