/****************************************************************************
 * DroneHub GCS — Fly View left tool strip (3D / Plan / guided actions / Setup / Analyze / Settings).
 *
 * The DroneHub toolbar logo toggles this strip instead of opening QGC's view-select menu,
 * so the view-navigation actions live here. Upstream v5.1.5 items are kept in order;
 * DroneHub adds Plan, Setup, Analyze and Settings.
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
    // stripGroup: ToolStrip draws a hairline where it changes (views, flight commands, tools)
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
            property int stripGroup: 0
            text:           qsTr("Plan")
            iconSource:     "/qmlimages/Plan.svg"
            onTriggered:    _root._switchView(function() { mainWindow.showPlanView() })
        },
        PreFlightCheckListShowAction {
            property int stripGroup: 1
            property string stripText: qsTr("Check")
            onTriggered: displayPreFlightChecklist()
        },
        GuidedActionTakeoff { property int stripGroup: 1 },
        GuidedActionLand { property int stripGroup: 1 },
        GuidedActionRTL {
            property int stripGroup: 1
            property string stripText: qsTr("Return")
        },
        GuidedActionPause { property int stripGroup: 1 },
        FlyViewAdditionalActionsButton {
            property int stripGroup: 1
            property string stripText: qsTr("Action")
        },
        FlyViewGripperButton { property int stripGroup: 1 },
        ToolStripAction {
            property int stripGroup: 2
            text:           qsTr("Setup")
            // Wrench, not gears: Gears read as a second "Settings" next to the CogWheel below.
            iconSource:     "/InstrumentValueIcons/wrench.svg"
            onTriggered:    _root._switchView(function() { mainWindow.showVehicleConfig() })
        },
        ToolStripAction {
            property int stripGroup: 2
            text:           qsTr("Analyze")
            iconSource:     "/qmlimages/Analyze.svg"
            onTriggered:    _root._switchView(function() { mainWindow.showAnalyzeTool() })
        },
        ToolStripAction {
            property int stripGroup: 2
            text:           qsTr("Settings")
            iconSource:     "/qmlimages/CogWheel.svg"
            onTriggered:    _root._switchView(function() { mainWindow.showSettingsTool() })
        }
    ]
}
