import QtQuick
import QtQuick.Layouts
import QtQuick.Controls

import QGroundControl
import QGroundControl.Controls

/// On/off setting. `text` keeps the name FactCheckBoxSlider uses, so the page generator can swap them.
SettingRow {
    id:     root
    label:  text

    property string text:           fact ? fact.label : ""
    property var    checkedValue:   fact && fact.typeIsBool ? true : 1
    property var    uncheckedValue: fact && fact.typeIsBool ? false : 0
    readonly property bool checked: fact ? fact.value !== uncheckedValue : false

    AbstractButton {
        id:                     toggle
        Layout.preferredWidth:  Math.round(52 * root._k)
        Layout.preferredHeight: Math.round(40 * root._k)
        focusPolicy:            Qt.TabFocus
        hoverEnabled:           !ScreenTools.isMobile
        opacity:                enabled ? 1 : 0.45
        onClicked:              root.fact.value = root.checked ? root.uncheckedValue : root.checkedValue
        Accessible.role:        Accessible.CheckBox
        Accessible.name:        root.text
        Accessible.checked:     root.checked

        contentItem: Item {
            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width:                  parent.width
                height:                 Math.round(30 * root._k)
                radius:                 height / 2
                color:                  root.checked ? Theme.brandPrimary : toggle.hovered ? "#38FFFFFF" : "#29FFFFFF"
                border.width:           1
                border.color:           toggle.visualFocus || root.checked ? Theme.telemetryAccent : Theme.fieldEdge
                Behavior on color       { ColorAnimation { duration: 120 } }

                Rectangle {
                    x:                      root.checked ? parent.width - width - y : y
                    y:                      Math.round(4 * root._k)
                    width:                  parent.height - y * 2
                    height:                 width
                    radius:                 width / 2
                    color:                  Theme.textPrimary
                    Behavior on x           { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
                }
            }
        }
    }
}
