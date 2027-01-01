import QtQuick

import QGroundControl
import QGroundControl.Controls

/// Shown while a change of the parameter waits: the value the vehicle still has. A click drops the change.
Rectangle {
    id:             root
    property var    fact:   null
    property real   maximumTextWidth: Math.round(190 * _k)
    /// The user dropped the change
    signal dropped()
    readonly property var  stage: QGroundControl.corePlugin.stagedParameters
    readonly property real _k:    ScreenTools.defaultFontPixelHeight / 16

    implicitHeight: Math.round(20 * _k)
    width:          chipRow.implicitWidth + Math.round(16 * root._k)
    visible:        { void(stage.revision); return fact ? stage.contains(fact) : false }
    radius:         Math.round(Theme.radiusChip * root._k)
    color:          chipMouse.containsMouse ? Theme.accentWashStrong : Theme.accentWash

    Accessible.role: Accessible.Button
    Accessible.name: qsTr("Drop this change")

    Row {
        id:                 chipRow
        anchors.centerIn:   parent
        spacing:            Math.round(5 * root._k)

        QGCColoredImage {
            anchors.verticalCenter: parent.verticalCenter
            width:                  Math.round(13 * root._k)
            height:                 width
            sourceSize.height:      height
            source:                 "/InstrumentValueIcons/reload.svg"
            color:                  Theme.telemetryAccent
        }
        Text {
            anchors.verticalCenter: parent.verticalCenter
            width:                  Math.min(implicitWidth, root.maximumTextWidth)
            elide:                  Text.ElideRight
            text: {
                void(root.stage.revision)
                const change = root.fact ? root.stage.changes.find(entry => entry.name === root.fact.name) : undefined
                return change ? qsTr("now %1").arg(change.from) : ""
            }
            color:                  Theme.telemetryAccent
            font.family:            Theme.fontFamilyUi
            font.pixelSize:         Math.round(12.5 * root._k)
            font.weight:            Font.Medium
        }
    }
    MouseArea {
        id:                 chipMouse
        anchors.fill:       parent
        anchors.margins:    -Math.round(8 * root._k)
        hoverEnabled:       !ScreenTools.isMobile
        cursorShape:        Qt.PointingHandCursor
        onClicked: {
            root.dropped()
            root.stage.discard(root.fact)
        }
    }
}
