/****************************************************************************
 * DroneHub GCS — Fly View additional actions panel (MAVLink confirm + categories).
 ****************************************************************************/

import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls
import QGroundControl.FactControls

ColumnLayout {
    property var additionalActions
    property var mavlinkActions
    property var customActions

    property var  _activeVehicle:       QGroundControl.multiVehicleManager.activeVehicle
    property var  _guidedController:    globals.guidedControllerFlyView

    // Bundled action JSON (DroneHub-flyview-actions.json) is written in English; the labels,
    // descriptions and " · " category prefixes are translated here ("MavlinkActionLabel"
    // context), so the panel follows the app language. User-written actions without a
    // translation are shown as written. Kept in sync with the JSON by tools/check-mavlink-actions.py.
    readonly property var _translatableActionText: [
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Arm"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Flight · Arm the vehicle (MAV_CMD_COMPONENT_ARM_DISARM)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Disarm"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Flight · Disarm the vehicle (MAV_CMD_COMPONENT_ARM_DISARM)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Land"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Flight · Start landing (MAV_CMD_NAV_LAND)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Return to Launch"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Flight · Return to the home position (MAV_CMD_NAV_RETURN_TO_LAUNCH)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Start Mission"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Flight · Start the active mission (MAV_CMD_MISSION_START)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Speed 5 m/s"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Flight · Set ground speed to 5 m/s (MAV_CMD_DO_CHANGE_SPEED, SPEED_TYPE_GROUNDSPEED)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Set Home Here"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Flight · Set the current position as home (MAV_CMD_DO_SET_HOME)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Photo"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Payload · Take a single photo (MAV_CMD_IMAGE_START_CAPTURE)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Photo — Series"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Payload · Start a photo series (MAV_CMD_IMAGE_START_CAPTURE)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Photo — Stop"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Payload · Stop the photo series (MAV_CMD_IMAGE_STOP_CAPTURE)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Video — Start"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Payload · Start video recording (MAV_CMD_VIDEO_START_CAPTURE)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Video — Stop"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Payload · Stop video recording (MAV_CMD_VIDEO_STOP_CAPTURE)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Camera — Trigger"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Payload · Camera trigger (MAV_CMD_DO_DIGICAM_CONTROL)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Gimbal — Center"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Payload · Gimbal neutral position (MAV_CMD_DO_MOUNT_CONTROL)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Gimbal — Down"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Payload · Gimbal 45° down (MAV_CMD_DO_MOUNT_CONTROL)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Gimbal — Down 90° (Nadir)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Payload · Gimbal 90° down / nadir (MAV_CMD_DO_MOUNT_CONTROL)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Gripper — Grab"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Payload · Close the gripper (MAV_CMD_DO_GRIPPER)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Gripper — Release"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Payload · Open the gripper (MAV_CMD_DO_GRIPPER)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Parachute — Deploy"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Safety · Deploy the parachute (MAV_CMD_DO_PARACHUTE)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Relay 1 — On"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Payload · Relay 1 on (MAV_CMD_DO_SET_RELAY)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Relay 1 — Off"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Payload · Relay 1 off (MAV_CMD_DO_SET_RELAY)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Servo — On"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Payload · Servo 1 maximum position (MAV_CMD_DO_SET_SERVO)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Servo — Off"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Payload · Servo 1 minimum position (MAV_CMD_DO_SET_SERVO)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Fence — Enable"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Safety · Enable the geofence (MAV_CMD_DO_FENCE_ENABLE)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Fence — Disable"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Safety · Disable the geofence (MAV_CMD_DO_FENCE_ENABLE)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Log — Start"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Logging · Start onboard logging (MAV_CMD_LOGGING_START)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Log — Stop"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Logging · Stop onboard logging (MAV_CMD_LOGGING_STOP)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Reboot FC"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Safety · Reboot the autopilot (MAV_CMD_PREFLIGHT_REBOOT_SHUTDOWN)"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Flight"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Payload"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Safety"),
        QT_TRANSLATE_NOOP("MavlinkActionLabel", "Logging")
    ]

    /// Translated action text (label or description); untranslated text passes through.
    function _tr(text) {
        return text ? qsTranslate("MavlinkActionLabel", text) : ""
    }

    function _categoryLabel(description) {
        if (!description) {
            return ""
        }
        const dot = description.indexOf(" · ")
        return dot > 0 ? description.substring(0, dot) : ""
    }

    /// Untranslated category key (sorting/grouping); _tr() it for display.
    function _actionCategory(action) {
        const label = _categoryLabel(action.description)
        if (label !== "") {
            return label
        }
        return "Other"
    }

    function _categorySortKey(category) {
        switch (category) {
        // English keys (bundled JSON v6+) and the Georgian keys of user files from 1.1.4 and older.
        case "Flight":      case "ფრენა":       return 0
        case "Payload":     case "ტვირთი":      return 1
        case "Safety":      case "უსაფრთხოება": return 2
        case "Logging":     case "ლოგირება":    return 3
        default:            return 4
        }
    }

    function _categoryDisplay(category) {
        return category === "Other" ? qsTr("Other") : _tr(category)
    }

    /// Bundled actions that the ring of functions around the HUD lens offers, with its own checks
    readonly property var _inRing: ["Arm", "Disarm", "Land", "Return to Launch", "Start Mission"]

    /// Bundled actions that PX4 answers with "unsupported"
    readonly property var _notForPx4: ["Servo — On", "Servo — Off", "Relay 1 — On", "Relay 1 — Off", "Fence — Enable", "Fence — Disable"]

    FactPanelController { id: paramController }

    /// True when the vehicle says that this part is not set up
    function _isOff(name, offValue) {
        return paramController.parameterExists(-1, name) && paramController.getParameterFact(-1, name).rawValue === offValue
    }

    /// Bundled commands for hardware that this vehicle does not have. A gimbal or a camera that reports itself over MAVLink counts.
    function _missingHardware(label) {
        const v = _activeVehicle
        if (!v || !v.parameterManager.parametersReady) {
            return false
        }
        const px4 = v.px4Firmware
        if (label.startsWith("Gimbal")) {
            return v.gimbalController.gimbals.count === 0 && (px4 ? _isOff("MNT_MODE_IN", -1) : _isOff("MNT1_TYPE", 0))
        }
        if (label.startsWith("Photo") || label.startsWith("Video") || label.startsWith("Camera")) {
            // Without a real camera the list holds a stand-in of QGC itself
            const cameras = v.cameraManager.cameras
            return (cameras.count === 0 || cameras.get(0).vendor === "QGroundControl") && (px4 ? _isOff("TRIG_MODE", 0) || !paramController.parameterExists(-1, "TRIG_MODE") : _isOff("CAM1_TYPE", 0))
        }
        if (label.startsWith("Gripper")) {
            return px4 ? _isOff("PD_GRIPPER_EN", 0) : _isOff("GRIP_ENABLE", 0)
        }
        if (label.startsWith("Parachute")) {
            return !px4 && _isOff("CHUTE_ENABLED", 0)
        }
        if (label.startsWith("Relay 1")) {
            return !px4 && _isOff("RELAY1_FUNCTION", 0)
        }
        return false
    }

    function _sortedMavlinkActions() {
        if (!mavlinkActions) {
            return []
        }
        const items = []
        const isPx4 = _activeVehicle && _activeVehicle.px4Firmware
        for (let i = 0; i < mavlinkActions.count; i++) {
            const action = mavlinkActions.get(i)
            if (action) {
                if (!isPx4 && action.label && action.label.indexOf("PX4 —") === 0) {
                    continue
                }
                if (isPx4 && _notForPx4.includes(action.label)) {
                    continue
                }
                if (_inRing.includes(action.label) || (_translatableActionText.includes(action.label) && _missingHardware(action.label))) {
                    continue
                }
                items.push(action)
            }
        }
        items.sort(function(a, b) {
            const catA = _actionCategory(a)
            const catB = _actionCategory(b)
            const keyDiff = _categorySortKey(catA) - _categorySortKey(catB)
            if (keyDiff !== 0) {
                return keyDiff
            }
            return _tr(a.label).localeCompare(_tr(b.label))
        })
        return items
    }

    function _runMavlinkAction(action) {
        if (!action || !_activeVehicle) {
            return
        }
        const vehicle = _activeVehicle
        const confirm = action.requiresConfirm
        dropPanel.hide()   // destroys this panel — only use locals from here on
        if (confirm) {
            mainWindow.showMavlinkActionConfirm(action, vehicle)
        } else {
            action.sendTo(vehicle)
        }
    }

    // Pre-defined guided actions: the others are in the ring around the HUD lens
    Repeater {
        model: additionalActions.model.filter(entry => entry.action === _guidedController.actionChangeLoiterRadius)

        QGCButton {
            Layout.fillWidth:   true
            text:               modelData.title
            visible:            modelData.visible

            onClicked: {
                dropPanel.hide()
                _guidedController.confirmAction(modelData.action)
            }
        }
    }

    // Custom Build Actions
    Repeater {
        model: customActions.model

        QGCButton {
            Layout.fillWidth:   true
            text:               modelData.title
            visible:            modelData.visible

            onClicked: {
                dropPanel.hide()
                _guidedController.confirmAction(modelData.action)
            }
        }
    }

    // User-defined Mavlink Actions (grouped by category prefix in description)
    Repeater {
        model: _activeVehicle ? _sortedMavlinkActions() : []

        delegate: ColumnLayout {
            Layout.fillWidth:   true
            spacing:            ScreenTools.defaultFontPixelWidth * 0.35

            property string sectionLabel: {
                const cat = _actionCategory(modelData)
                if (index === 0) {
                    return cat
                }
                const prev = _sortedMavlinkActions()[index - 1]
                const prevCat = prev ? _actionCategory(prev) : ""
                return cat !== prevCat ? cat : ""
            }

            QGCLabel {
                Layout.fillWidth:   true
                text:               _categoryDisplay(parent.sectionLabel)
                visible:            parent.sectionLabel !== ""
                font.bold:          true
            }

            QGCButton {
                Layout.fillWidth:   true
                text:               _tr(modelData.label)

                onClicked: _runMavlinkAction(modelData)
            }
        }
    }
}
