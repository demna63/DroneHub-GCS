import QtQuick
import QtQuick.Layouts
import QtQuick.Controls

import QGroundControl
import QGroundControl.Controls

/// Value on a slider with an exact field next to it, and an optional on/off switch.
SettingRow {
    id: root

    property bool   showEnableCheckbox:     false
    property bool   enableCheckBoxChecked:  true
    property bool   allowUsingMinMax:       false
    property var    sliderMin:              undefined
    property var    sliderMax:              undefined
    signal enableCheckboxClicked

    readonly property var  _min:        sliderMin !== undefined ? sliderMin : fact.userMin !== undefined ? fact.userMin : allowUsingMinMax ? fact.min : undefined
    readonly property var  _max:        sliderMax !== undefined ? sliderMax : fact.userMax !== undefined ? fact.userMax : allowUsingMinMax ? fact.max : undefined
    readonly property bool _active:     !showEnableCheckbox || enableCheckBoxChecked

    AbstractButton {
        visible:                root.showEnableCheckbox
        Layout.preferredWidth:  Math.round(36 * root._k)
        Layout.preferredHeight: Math.round(Theme.controlHeight * root._k)
        focusPolicy:            Qt.TabFocus
        Accessible.role:        Accessible.CheckBox
        Accessible.name:        root.label
        Accessible.checked:     root.enableCheckBoxChecked
        onClicked: {
            root.enableCheckBoxChecked = !root.enableCheckBoxChecked
            root.enableCheckboxClicked()
        }
        contentItem: Item {
            QGCColoredImage {
                anchors.centerIn:   parent
                width:              Math.round(22 * root._k)
                height:             width
                sourceSize.height:  height
                source:             root.enableCheckBoxChecked ? "/InstrumentValueIcons/checkmark-outline.svg" : "/InstrumentValueIcons/close-outline.svg"
                color:              root.enableCheckBoxChecked ? Theme.telemetryAccent : Theme.textOnGlassQuiet
            }
        }
    }

    Slider {
        id:                     slider
        visible:                root._min !== undefined && root._max !== undefined
        enabled:                root._active
        opacity:                enabled ? 1 : 0.4
        from:                   visible ? root._min : 0
        to:                     visible ? root._max : 1
        wheelEnabled:           false
        padding:                0
        Layout.preferredWidth:  Math.round((Theme.settingsNarrow ? 110 : 150) * root._k)
        Layout.preferredHeight: Math.round(Theme.controlHeight * root._k)
        onMoved:                root.fact.value = value
        Accessible.name:        root.label

        Binding on value {
            when:   !slider.pressed && slider.visible
            value:  root.fact ? Math.max(slider.from, Math.min(slider.to, root.fact.value)) : 0
        }

        background: Rectangle {
            y:      (parent.height - height) / 2
            width:  parent.width
            height: Math.round(4 * root._k)
            radius: height / 2
            color:  Theme.meterTrack

            Rectangle {
                width:  slider.handle.x + slider.handle.width / 2
                height: parent.height
                radius: height / 2
                color:  Theme.telemetryAccent
            }
        }
        handle: Rectangle {
            x:              slider.visualPosition * (slider.width - width)
            y:              (slider.height - height) / 2
            width:          Math.round(20 * root._k)
            height:         width
            radius:         width / 2
            color:          Theme.textPrimary
            border.width:   slider.visualFocus ? 3 : 0
            border.color:   Theme.telemetryAccent
        }
    }

    SettingField {
        fact:                   root.fact
        enabled:                root._active
        Layout.preferredWidth:  Math.round(92 * root._k)
    }
}
