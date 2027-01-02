import QtQuick
import QtQuick.Controls

import QGroundControl
import QGroundControl.Controls

import "PidMetrics.js" as PidMetrics

/// Staged controller gain with a small step down and up, for gains side by side. Its height does not depend on
/// whether a change waits, so nothing moves under the pointer.
Column {
    id:         root
    spacing:    Math.round(4 * _k)
    visible:    !!fact

    property string label
    property string description
    property var    fact:   null
    /// The buttons stay in this range; a typed number has the limits of the parameter
    property real   from:   fact ? fact.min : 0
    property real   to:     fact ? fact.max : 1

    readonly property var  stage:   QGroundControl.corePlugin.stagedParameters
    readonly property bool staged:  { void(stage.revision); return fact ? stage.contains(fact) : false }
    readonly property real _value:  { void(stage.revision); return fact ? (void(fact.value), Number(stage.value(fact))) : NaN }
    readonly property real _was:    { void(stage.revision); return fact ? (void(fact.value), Number(stage.vehicleValue(fact))) : NaN }
    /// About a twentieth of what the vehicle has, so a press is a small change at any gain
    readonly property real _step:   PidMetrics.niceStep(_was > 0 ? _was / 20 : Math.max(1e-6, (to - from) / 100))
    readonly property real _k:      ScreenTools.defaultFontPixelHeight / 16

    function _go(direction) {
        const next = _value + direction * _step
        const limited = direction > 0 ? Math.min(next, to) : Math.max(next, from)
        input.invalid = stage.set(fact, Number(limited.toPrecision(6))) !== ""
    }

    Item {
        width:  parent.width
        height: Math.round(20 * root._k)
        Text {
            anchors.verticalCenter: parent.verticalCenter
            width:                  parent.width - (chip.visible ? chip.width + Math.round(6 * root._k) : 0)
            text:                   root.label
            elide:                  Text.ElideRight
            color:                  Theme.textPrimary
            font.family:            Theme.fontFamilyUi
            font.pixelSize:         Math.round(15 * root._k)
            font.weight:            Font.DemiBold
        }
        ParamNowChip {
            id:                 chip
            anchors.right:      parent.right
            height:             parent.height
            maximumTextWidth:   Math.round(84 * root._k)
            fact:               root.fact
        }
    }
    Rectangle {
        width:          parent.width
        height:         Math.round(Theme.controlHeight * root._k)
        radius:         Math.round(Theme.radiusControl * root._k)
        color:          Theme.fieldFill
        border.width:   1
        border.color:   input.invalid ? Theme.warning : root.staged ? Theme.telemetryAccent : Theme.fieldEdge

        ParamCell {
            id:                     input
            x:                      Math.round(36 * root._k)
            width:                  parent.width - x * 2
            height:                 parent.height
            fact:                   root.fact
            leftPadding:            0
            rightPadding:           0
            horizontalAlignment:    TextInput.AlignHCenter
            font.weight:            Font.DemiBold
            background:             Item { FocusRing { shown: input.activeFocus; gap: -3 } }
            Accessible.name:        root.label
        }
        Repeater {
            model: [-1, 1]
            AbstractButton {
                id: stepButton
                required property int modelData
                objectName:     modelData < 0 ? "less" : "more"
                x:              modelData < 0 ? 0 : parent.width - width
                width:          Math.round(36 * root._k)
                height:         parent.height
                focusPolicy:    Qt.TabFocus
                hoverEnabled:   !ScreenTools.isMobile
                autoRepeat:     true
                enabled:        !!root.fact && !root.stage.writing && (modelData < 0 ? root._value > root.from : root._value < root.to)
                opacity:        enabled ? 1 : 0.35
                onClicked:      root._go(modelData)
                Accessible.name: root.label + ", " + (modelData < 0 ? qsTranslate("SettingStepper", "Decrease") : qsTranslate("SettingStepper", "Increase"))
                background: Rectangle {
                    radius: Math.round(Theme.radiusControl * root._k)
                    color:  stepButton.pressed ? Theme.brandPrimary : stepButton.hovered ? Theme.fieldHover : "transparent"
                    FocusRing { shown: stepButton.visualFocus; gap: -1 }
                }
                contentItem: Item {
                    Repeater {
                        model: stepButton.modelData < 0 ? 1 : 2
                        Rectangle {
                            required property int index
                            anchors.centerIn:   parent
                            width:              Math.round(12 * root._k)
                            height:             Math.max(2, Math.round(1.8 * root._k))
                            radius:             height / 2
                            rotation:           index * 90
                            color:              Theme.textPrimary
                        }
                    }
                }
            }
        }
    }
    Text {
        width:                  parent.width
        text:                   root.fact ? root.fact.name : ""
        elide:                  Text.ElideRight
        horizontalAlignment:    Text.AlignHCenter
        color:                  Theme.textOnGlassQuiet
        font.family:            Theme.fontFamilyUi
        font.pixelSize:         Math.round(12.5 * root._k)
    }
    Text {
        width:                  parent.width
        text:                   root.description
        elide:                  Text.ElideRight
        horizontalAlignment:    Text.AlignHCenter
        color:                  Theme.textOnGlass
        font.family:            Theme.fontFamilyUi
        font.pixelSize:         Math.round(13 * root._k)
    }
}
