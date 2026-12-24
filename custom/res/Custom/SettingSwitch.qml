import QtQuick
import QtQuick.Layouts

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

    ToggleButton {
        on:                 root.checked
        onClicked:          root.fact.value = root.checked ? root.uncheckedValue : root.checkedValue
        Accessible.name:    root.text
    }
}
