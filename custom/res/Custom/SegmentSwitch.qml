import QtQuick
import QtQuick.Controls

import QGroundControl
import QGroundControl.Controls

/// A few choices side by side, one of them in use.
Rectangle {
    id:                 root
    property var        options:    []      ///< names shown
    property int        current:    0
    /// objectName of a segment; for tests
    property var        nameOf:     (index) => ""
    signal chosen(int index)

    readonly property real _k: ScreenTools.defaultFontPixelHeight / 16

    implicitWidth:      row.width + Math.round(6 * _k)
    implicitHeight:     Math.round(Theme.controlHeight * _k)
    radius:             Math.round(Theme.radiusControl * _k)
    color:              Theme.fieldFill
    border.width:       1
    border.color:       Theme.fieldEdge
    opacity:            enabled ? 1 : 0.45

    Row {
        id:                 row
        anchors.centerIn:   parent
        Repeater {
            model: root.options
            AbstractButton {
                id:             segment
                required property int    index
                required property string modelData
                readonly property bool   current: root.current === index
                objectName:     root.nameOf(index)
                height:         Math.round(34 * root._k)
                width:          caption.implicitWidth + Math.round(34 * root._k)
                hoverEnabled:   !ScreenTools.isMobile
                focusPolicy:    Qt.TabFocus
                onClicked:      root.chosen(index)
                Accessible.role: Accessible.RadioButton
                Accessible.name: modelData
                background: Rectangle {
                    radius:         Math.round(Theme.radiusSegment * root._k)
                    color:          segment.current ? Theme.selectedFill : segment.hovered ? Theme.segmentHover : "transparent"
                    border.width:   segment.visualFocus ? 1 : 0
                    border.color:   Theme.telemetryAccent
                }
                contentItem: Text {
                    id:                     caption
                    text:                   segment.modelData
                    color:                  segment.current ? Theme.textPrimary : Theme.textOnGlass
                    horizontalAlignment:    Text.AlignHCenter
                    verticalAlignment:      Text.AlignVCenter
                    font.family:            Theme.fontFamilyUi
                    font.pixelSize:         Math.round(14 * root._k)
                    font.weight:            segment.current ? Font.DemiBold : Font.Normal
                }
            }
        }
    }
}
