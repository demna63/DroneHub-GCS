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
    /// What the two ends of the slider feel like, left and right
    property string lowText
    property string highText
    /// The highest value is on the left: for parameters where a smaller number is the stronger one
    property bool   reversed:       false
    property alias  caution:        number.caution
    property alias  divider:        number.divider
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
        Layout.bottomMargin:    Math.round((root.lowText === "" ? 8 : 0) * root._k)
        enabled:                !number.stage.writing
        staged:                 number.staged
        from:                   root.reversed ? root.to : root.from
        to:                     root.reversed ? root.from : root.to
        // Arrow keys: a fiftieth of the range, always towards the side of the key
        stepSize:               (to - from) / 50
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
    RowLayout {
        Layout.fillWidth:       true
        Layout.bottomMargin:    Math.round(10 * root._k)
        visible:                root.lowText !== ""

        Repeater {
            model: [root.lowText, root.highText]
            Text {
                required property int    index
                required property string modelData
                Layout.fillWidth:       true
                Layout.preferredWidth:  1
                text:                   modelData
                horizontalAlignment:    index === 0 ? Text.AlignLeft : Text.AlignRight
                color:                  Theme.textOnGlassQuiet
                font.family:            Theme.fontFamilyUi
                font.pixelSize:         Math.round(13 * root._k)
                elide:                  Text.ElideRight
            }
        }
    }
}
