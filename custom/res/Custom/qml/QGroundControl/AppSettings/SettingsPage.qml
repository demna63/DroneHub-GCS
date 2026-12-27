import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// Settings page that scrolls up and down only. Its rows wrap or shrink to the width of the panel:
/// a switch pushed out to the right would be out of sight. PageWidthUITest checks every page.
Item {
    id: root

    default property alias contentItem: mainLayout.data
    property int sectionFilter: -1
    /// Shown above the page by AppSettings; a group with the same heading leaves its own out
    property string pageTitle: ""
    /// SettingsGroupLayout looks for this on its ancestors and drops its border
    readonly property bool flatSettingsGroups: true

    onSectionFilterChanged: flickable.contentY = 0

    QGCFlickable {
        id:             flickable
        objectName:     "settingsPageFlickable"
        anchors.fill:   parent
        contentWidth:   mainLayout.width
        contentHeight:  mainLayout.height
        clip:           true

        ColumnLayout {
            id:         mainLayout
            width:      root.width
            spacing:    Math.round(ScreenTools.defaultFontPixelHeight * 1.7)
        }
    }
}
