import QtQuick
import QtQuick.Layouts
import QtQuick.Controls

import QGroundControl
import QGroundControl.Controls
import QGroundControl.FactControls

/// Choice from a list. Up to three short options are shown side by side, longer lists as a drop-down.
SettingRow {
    id: root

    property alias comboBox:    combo
    property alias indexModel:  combo.indexModel

    readonly property var  _options:    fact ? fact.enumStrings : []
    readonly property bool _segmented:  _options.length > 1 && _options.length <= 3 && _options.join("").length <= 26

    Rectangle {
        visible:                root._segmented
        Layout.preferredWidth:  segments.width + Math.round(6 * root._k)
        Layout.preferredHeight: Math.round(Theme.controlHeight * root._k)
        radius:                 Math.round(Theme.radiusControl * root._k)
        color:                  Theme.fieldFill
        border.width:           1
        border.color:           Theme.fieldEdge
        opacity:                root.enabled ? 1 : 0.45

        Row {
            id:                 segments
            anchors.centerIn:   parent

            Repeater {
                model: root._segmented ? root._options : []

                AbstractButton {
                    id:             segment
                    required property int    index
                    required property string modelData
                    readonly property bool   current: combo.currentIndex === index

                    height:         Math.round(34 * root._k)
                    width:          segmentText.implicitWidth + Math.round(30 * root._k)
                    focusPolicy:    Qt.TabFocus
                    hoverEnabled:   !ScreenTools.isMobile
                    onClicked:      combo.activated(index)
                    Accessible.role: Accessible.RadioButton
                    Accessible.name: modelData

                    background: Rectangle {
                        radius:         Math.round(Theme.radiusSegment * root._k)
                        color:          segment.current ? Theme.selectedFill : segment.hovered ? Theme.segmentHover : "transparent"
                        border.width:   segment.visualFocus ? 1 : 0
                        border.color:   Theme.telemetryAccent
                    }
                    contentItem: Text {
                        id:                     segmentText
                        text:                   segment.modelData
                        color:                  segment.current ? Theme.textPrimary : Theme.textOnGlass
                        font.family:            Theme.fontFamilyUi
                        font.pixelSize:         Math.round(14 * root._k)
                        font.weight:            segment.current ? Font.DemiBold : Font.Normal
                        horizontalAlignment:    Text.AlignHCenter
                        verticalAlignment:      Text.AlignVCenter
                    }
                }
            }
        }
    }

    FactComboBox {
        id:                     combo
        visible:                !root._segmented
        fact:                   root.fact
        sizeToContents:         true
        padding:                Math.round(12 * root._k)
        font.family:            Theme.fontFamilyUi
        font.pointSize:         ScreenTools.defaultFontPointSize * 1.28
        leftPadding:            Math.round(15 * root._k)
        Layout.preferredHeight: Math.round(Theme.controlHeight * root._k)
        Layout.minimumWidth:    Math.round(150 * root._k)
        Layout.maximumWidth:    Math.round(240 * root._k)
        opacity:                enabled ? 1 : 0.45

        background: Rectangle {
            radius:         Math.round(Theme.radiusControl * root._k)
            color:          combo.hovered || combo.pressed ? Theme.fieldHover : Theme.fieldFill
            border.width:   1
            border.color:   combo.visualFocus ? Theme.telemetryAccent : Theme.fieldEdge
        }
        indicator: QGCColoredImage {
            anchors.right:          parent.right
            anchors.rightMargin:    Math.round(11 * root._k)
            anchors.verticalCenter: parent.verticalCenter
            width:                  Math.round(18 * root._k)
            height:                 width
            sourceSize.height:      height
            source:                 "/InstrumentValueIcons/cheveron-down.svg"
            color:                  Theme.textPrimary
        }
    }
}
