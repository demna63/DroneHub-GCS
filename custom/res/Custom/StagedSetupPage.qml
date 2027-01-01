import QtQuick

import QGroundControl
import QGroundControl.Controls

/// Setup page whose changes wait in the bar at the bottom until "Write to vehicle". The content gets
/// pageWidth and leaves bottomSpace free, so that the bar never covers the last row.
SetupPage {
    /// Theme.inSettingsPage(): controls take the size of the settings pages
    readonly property bool flatSettingsGroups:  true
    /// The changes of this page can be written in flight too, by holding the button
    property alias allowInFlight:               stagedBar.allowInFlight
    readonly property real pageWidth:           Math.min(availableWidth - ScreenTools.defaultFontPixelWidth, ScreenTools.defaultFontPixelHeight * 58)
    readonly property real bottomSpace:         stagedBar.height + ScreenTools.defaultFontPixelHeight * 3

    StagedBar {
        id:             stagedBar
        z:              1
        anchors.left:   parent.left
        anchors.right:  parent.right
        anchors.bottom: parent.bottom
    }
}
