import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// Staged controller gain for a narrow column: name and number, parameter id, slider, one line of help.
/// Its height does not depend on whether a change waits, so nothing moves under the pointer.
ColumnLayout {
    id:         root
    spacing:    Math.round(2 * _k)
    visible:    !!fact

    property string label
    property string description
    property var    fact:   null
    property real   from:   fact ? fact.min : 0
    property real   to:     fact ? fact.max : 1
    property string error

    readonly property var  stage:   QGroundControl.corePlugin.stagedParameters
    /// Staged value, or the vehicle's
    readonly property var  value:   { void(stage.revision); return fact ? (void(fact.value), stage.value(fact)) : undefined }
    readonly property bool staged:  { void(stage.revision); return fact ? stage.contains(fact) : false }
    readonly property real _k:      ScreenTools.defaultFontPixelHeight / 16
    readonly property real _now:    value === undefined ? from : Math.max(from, Math.min(to, Number(value)))
    /// At least a hundred steps over the range
    readonly property int  _decimals: Math.max(fact ? fact.decimalPlaces : 0, to > from ? Math.ceil(-Math.log10((to - from) / 100)) : 2, 0)
    property bool   _wholeText:     false

    function _refresh() {
        if (!input.activeFocus || !input._edited) {
            input.text = value === undefined ? "" : stage.numberText(fact, value)
        }
    }
    onValueChanged: {
        error = ""
        _refresh()
    }

    RowLayout {
        Layout.fillWidth:   true
        spacing:            Math.round(10 * root._k)
        Text {
            Layout.fillWidth:       true
            Layout.preferredWidth:  1
            text:                   root.label
            color:                  Theme.textPrimary
            wrapMode:               Text.WordWrap
            font.family:            Theme.fontFamilyUi
            font.pixelSize:         Math.round(15 * root._k)
            font.weight:            Font.Medium
        }
        ParamNumberInput {
            id:                     input
            // Room for 0.00365 beside "s^2/rad"
            Layout.preferredWidth:  Math.round(146 * root._k)
            implicitHeight:         Math.round(36 * root._k)
            units:                  root.fact ? root.fact.units : ""
            enabled:                !root.stage.writing
            invalid:                root.error !== ""
            changed:                root.staged
            accept:                 (text) => {
                const refused = root.stage.set(root.fact, text)
                root._refresh()
                root.error = refused
                return refused === ""
            }
            Component.onCompleted:  root._refresh()
            Accessible.name:        root.label
        }
    }
    Item {
        Layout.fillWidth:       true
        Layout.preferredHeight: Math.round(20 * root._k)
        Text {
            anchors.left:           parent.left
            anchors.right:          chip.visible ? chip.left : parent.right
            anchors.rightMargin:    Math.round(8 * root._k)
            anchors.verticalCenter: parent.verticalCenter
            text:                   root.fact ? root.fact.name : ""
            elide:                  Text.ElideRight
            color:                  Theme.textOnGlassQuiet
            font.family:            Theme.fontFamilyUi
            font.pixelSize:         Math.round(12.5 * root._k)
        }
        ParamNowChip {
            id:                     chip
            anchors.right:          parent.right
            height:                 parent.height
            maximumTextWidth:       Math.round(110 * root._k)
            fact:                   root.fact
            onDropped:              root.error = ""
        }
    }
    StagedSlider {
        id:                 slider
        Layout.fillWidth:   true
        enabled:            !root.stage.writing
        staged:             root.staged
        from:               root.from
        to:                 root.to
        value:              root._now
        onMoved: {
            root.error = root.stage.set(root.fact, Number(value.toFixed(root._decimals)))
            value = Qt.binding(() => root._now)
        }
        Accessible.name:    root.label
    }
    Text {
        id:                     help
        Layout.fillWidth:       true
        Layout.preferredWidth:  1
        Layout.bottomMargin:    Math.round(8 * root._k)
        visible:                text !== ""
        text:                   root.error !== "" ? root.error : root.description
        color:                  root.error !== "" ? Theme.warning : Theme.textOnGlassQuiet
        wrapMode:               Text.WordWrap
        maximumLineCount:       root._wholeText || root.error !== "" ? 20 : 1
        elide:                  Text.ElideRight
        font.family:            Theme.fontFamilyUi
        font.pixelSize:         Math.round(13 * root._k)

        // The whole text on a click
        MouseArea {
            anchors.fill:       parent
            anchors.margins:    -Math.round(4 * root._k)
            enabled:            help.truncated || root._wholeText
            cursorShape:        enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            onClicked:          root._wholeText = !root._wholeText
        }
    }
}
