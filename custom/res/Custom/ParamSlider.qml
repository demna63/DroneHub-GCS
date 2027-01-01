import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// Staged number with a slider under it. chosen() follows only what the user picks, so parameters that
/// depend on it are staged with it and never on their own.
ColumnLayout {
    id:         root
    spacing:    0
    visible:    !!fact

    property alias  label:          number.label
    property alias  description:    number.description
    property alias  fact:           number.fact
    property alias  secondary:      number.secondary
    property real   from:           fact ? fact.min : 0
    property real   to:             fact ? fact.max : 1
    /// At least a hundred steps over the range: the decimal places of the metadata can be too few for a small one
    property int    decimals:       Math.max(fact ? fact.decimalPlaces : 0, to > from ? Math.ceil(-Math.log10((to - from) / 100)) : 2, 0)
    signal chosen(real value)

    readonly property real _k:      ScreenTools.defaultFontPixelHeight / 16
    readonly property real _now:    number.value === undefined ? from : Math.max(from, Math.min(to, Number(number.value)))

    ParamNumber {
        id:                 number
        Layout.fillWidth:   true
        onAccepted:         (value) => root.chosen(value)
    }
    StagedSlider {
        id:                     slider
        Layout.fillWidth:       true
        Layout.bottomMargin:    Math.round(8 * root._k)
        enabled:                !number.stage.writing
        staged:                 number.staged
        from:                   root.from
        to:                     root.to
        value:                  root._now
        onMoved: {
            const picked = Number(value.toFixed(root.decimals))
            number.error = number.stage.set(root.fact, picked)
            if (number.error === "") {
                root.chosen(picked)
            }
            value = Qt.binding(() => root._now)
        }
        Accessible.name:        root.label
    }
}
