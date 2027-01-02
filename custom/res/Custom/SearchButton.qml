import QtQuick
import QtQuick.Controls

import QGroundControl
import QGroundControl.Controls

/// Opens the app-wide search (Ctrl+K, Cmd+K on macOS).
AbstractButton {
    id:             root
    implicitWidth:  showLabel ? row.implicitWidth + Theme.spacingUnit * 3.5 : height
    hoverEnabled:   !ScreenTools.isMobile
    focusPolicy:    Qt.TabFocus
    onClicked:      mainWindow.showSearch()

    /// "Search" and the shortcut next to the icon
    property bool showLabel: false

    Accessible.name:    qsTr("Search")
    ToolTip.visible:    hovered && !showLabel
    ToolTip.delay:      400
    ToolTip.text:       qsTr("Search (%1)").arg(_shortcut)

    readonly property string _shortcut: Qt.platform.os === "osx" ? "\u2318K" : "Ctrl+K"

    background: Rectangle {
        radius:         height / 2
        color:          root.hovered ? Qt.lighter(Theme.glassPill, 1.6) : Theme.glassPill
        border.width:   1
        border.color:   Theme.glassEdge
        FocusRing { shown: root.visualFocus }
    }
    contentItem: Item {
        Row {
            id:                 row
            anchors.centerIn:   parent
            spacing:            Theme.spacingUnit
            QGCColoredImage {
                anchors.verticalCenter: parent.verticalCenter
                width:                  Math.round(ScreenTools.defaultFontPixelHeight * 1.05)
                height:                 width
                sourceSize.height:      height
                source:                 "/InstrumentValueIcons/search.svg"
                color:                  Theme.textPrimary
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                visible:                root.showLabel
                text:                   qsTr("Search")
                color:                  Theme.textPrimary
                font.family:            Theme.fontFamilyUi
                font.pixelSize:         Math.round(ScreenTools.defaultFontPixelHeight * 0.9)
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                visible:                root.showLabel && !ScreenTools.isMobile
                text:                   root._shortcut
                color:                  Theme.textOnGlassQuiet
                font.family:            Theme.fontFamilyUi
                font.pixelSize:         Math.round(ScreenTools.defaultFontPixelHeight * 0.8)
            }
        }
    }
}
