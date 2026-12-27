/****************************************************************************
 * DroneHub GCS — Fly View left tool strip (3D / Plan / payload actions / Setup / Analyze / Settings).
 *
 * The DroneHub toolbar logo toggles this strip instead of opening QGC's view-select menu,
 * so the view-navigation actions live here. Upstream v5.1.5 items are kept in order;
 * DroneHub adds Plan, Setup, Analyze and Settings. Takeoff, Land, Return, Pause and the checklist
 * are in the ring of functions around the HUD lens (FlyViewCustomLayer).
 *
 * `import QGroundControl.FlyView` is explicit because CustomOverrideInterceptor serves this
 * file from qrc:/Custom/qml/..., where implicit same-directory type lookup does not apply.
 ****************************************************************************/

import QtQml.Models

import QGroundControl
import QGroundControl.Controls
import QGroundControl.Viewer3D
import QGroundControl.FlyView

ToolStripActionList {
    id: _root

    signal displayPreFlightChecklist

    /// Switch views through MainWindow's guard (blocks while a plan has unsaved validation errors).
    function _switchView(showFn) {
        if (mainWindow.allowViewSwitch()) {
            showFn()
        }
    }

    // stripText: shorter name for the rail; the full one stays in the tooltip and for screen readers.
    // stripGroup: ToolStrip draws a hairline where it changes (views, payload actions, tools)
    model: [
        ToolStripAction {
            property int stripGroup: 0
            text:           qsTr("Search")
            iconSource:     "/InstrumentValueIcons/search.svg"
            // Elsewhere the magnifier in the toolbar; on a phone that one is scrolled out of view
            visible:        ScreenTools.isMobile
            onTriggered:    mainWindow.showSearch()
        },
        Viewer3DShowAction { property int stripGroup: 0 },
        ToolStripAction {
            property int    stripGroup: 0
            property bool   stripDot:   mainWindow.planUnsaved
            property string stripText:  qsTr("Plan")
            objectName:     "flyToolStrip_plan"
            text:           stripDot ? qsTr("Plan (not saved or uploaded)") : qsTr("Plan")
            iconSource:     "/qmlimages/Plan.svg"
            onTriggered:    _root._switchView(function() { mainWindow.showPlanView() })
        },
        FlyViewAdditionalActionsButton {
            property int stripGroup: 1
            // The commands of flight are in the ring of functions around the lens
            property string stripText: qsTr("More")
        },
        FlyViewGripperButton { property int stripGroup: 1 },
        ToolStripAction {
            property int stripGroup: 2
            objectName:     "flyToolStrip_setup"
            text:           qsTr("Setup")
            // Wrench, not gears: Gears read as a second "Settings" next to the CogWheel below.
            iconSource:     "/InstrumentValueIcons/wrench.svg"
            onTriggered:    _root._switchView(function() { mainWindow.showVehicleConfig() })
        },
        ToolStripAction {
            property int stripGroup: 2
            objectName:     "flyToolStrip_analyze"
            text:           qsTr("Analyze")
            iconSource:     "/qmlimages/Analyze.svg"
            onTriggered:    _root._switchView(function() { mainWindow.showAnalyzeTool() })
        },
        ToolStripAction {
            property int stripGroup: 2
            property string stripText: qsTr("Options")
            objectName:     "flyToolStrip_settings"
            text:           qsTr("Settings")
            iconSource:     "/qmlimages/CogWheel.svg"
            onTriggered:    _root._switchView(function() { mainWindow.showSettingsTool() })
        }
    ]
}
