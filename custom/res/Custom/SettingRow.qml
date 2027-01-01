import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// One line of a settings page: name and description on the left, the control on the right.
/// A value that differs from its default shows a chip with that default; a click restores it.
/// Children go to the control side.
GridLayout {
    id:             root
    columns:        Theme.settingsNarrow && _controlWidth > 80 * _k ? 1 : 2
    columnSpacing:  Math.round(16 * _k)
    rowSpacing:     Math.round(8 * _k)

    default property alias controls:    controlSlot.data

    property string label:              fact ? fact.label : ""
    property string description:        fact ? fact.shortDescription : ""
    property Fact   fact:               null
    /// Free text (paths, addresses) has no useful default to go back to
    property bool   resettable:         fact && !fact.typeIsString && fact.defaultValueAvailable

    readonly property real _k:          ScreenTools.defaultFontPixelHeight / 16
    readonly property real _controlWidth: controlSlot.implicitWidth
    readonly property bool _changed:    resettable && !fact.valueEqualsDefault

    function _defaultText() {
        if (!_changed || fact.typeIsBool) {
            return ""
        }
        for (let i = 0; i < fact.enumValues.length; i++) {
            if (fact.enumValues[i] == fact.defaultValue) {
                return qsTr("Default: %1").arg(fact.enumStrings[i])
            }
        }
        return fact.enumValues.length > 0 ? "" : qsTr("Default: %1").arg(fact.defaultValueString + (fact.units !== "" ? " " + fact.units : ""))
    }

    ColumnLayout {
        Layout.fillWidth:       true
        Layout.preferredWidth:  1   // the texts wrap; they must not widen the page
        Layout.minimumWidth:    Math.round(110 * root._k)
        Layout.topMargin:       Math.round(2 * root._k)
        Layout.bottomMargin:    Math.round(2 * root._k)
        spacing:                Math.round(2 * root._k)
        opacity:                root.enabled ? 1 : 0.5

        // The chip goes to a line of its own when it does not fit beside the name
        Flow {
            id:                 nameFlow
            Layout.fillWidth:   true
            spacing:            Math.round(10 * root._k)

            Text {
                width:                  Math.min(Math.ceil(implicitWidth), nameFlow.width)
                text:                   root.label
                color:                  Theme.textPrimary
                font.family:            Theme.fontFamilyUi
                font.pixelSize:         Math.round(15 * root._k)
                font.weight:            Font.Medium
                wrapMode:               Text.WordWrap
            }
            Rectangle {
                id:                     chip
                height:                 Math.round(24 * root._k)
                width:                  chipRow.implicitWidth + Math.round(16 * root._k)
                visible:                root._changed && root.enabled
                radius:                 Math.round(Theme.radiusChip * root._k)
                color:                  chipMouse.containsMouse ? Theme.accentWashStrong : Theme.accentWash

                Accessible.role:        Accessible.Button
                Accessible.name:        qsTr("Reset to default")
                Accessible.onPressAction: root.fact.value = root.fact.defaultValue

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
                        text:                   root._defaultText()
                        visible:                text !== "" && !Theme.settingsNarrow
                        width:                  Math.min(implicitWidth, nameFlow.width - Math.round(34 * root._k))
                        elide:                  Text.ElideRight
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
                    onClicked:          root.fact.value = root.fact.defaultValue
                }
            }
        }
        Text {
            Layout.fillWidth:   true
            text:               root.description
            visible:            text !== "" && text !== root.label
            color:              Theme.textOnGlassQuiet
            font.family:        Theme.fontFamilyUi
            font.pixelSize:     Math.round(13 * root._k)
            wrapMode:           Text.WordWrap
        }
    }

    RowLayout {
        id:                 controlSlot
        Layout.alignment:   (root.columns === 1 ? Qt.AlignLeft : Qt.AlignRight) | Qt.AlignVCenter
        spacing:            Math.round(10 * root._k)
    }
}
