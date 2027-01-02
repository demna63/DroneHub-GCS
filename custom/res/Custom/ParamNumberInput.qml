import QtQuick
import QtQuick.Controls

import QGroundControl
import QGroundControl.Controls

/// Number field in the settings style. It holds text only; the page decides what to do with it.
TextField {
    id:                 root
    property string units
    /// Called with Enter and when the field loses focus after an edit; returns false to refuse the text
    property var    accept: null
    property bool   invalid: false
    property bool   changed: false  ///< waits to be written
    property bool   _edited: false
    readonly property real _k: ScreenTools.defaultFontPixelHeight / 16

    /// Takes over what was typed. False when the page refused it.
    function commit() {
        if (!_edited) {
            return true
        }
        _edited = false
        return accept ? accept(text.trim().replace(",", ".")) : true
    }

    implicitHeight:     Math.round(Theme.controlHeight * _k)
    implicitWidth:      Math.round(150 * _k)
    leftPadding:        Math.round(12 * _k)
    rightPadding:       unitText.visible ? unitText.width + Math.round(18 * _k) : leftPadding
    verticalAlignment:  TextInput.AlignVCenter
    selectByMouse:      true
    inputMethodHints:   Qt.ImhFormattedNumbersOnly
    color:              Theme.textPrimary
    selectionColor:     Theme.brandPrimary
    selectedTextColor:  Theme.textPrimary
    font.family:        Theme.fontFamilyUi
    font.pixelSize:     Math.round(15 * _k)
    opacity:            enabled ? 1 : 0.45
    onTextEdited:       _edited = true
    onEditingFinished:  commit()
    onActiveFocusChanged: if (activeFocus) { selectAll() }

    background: Rectangle {
        radius:         Math.round(Theme.radiusControl * root._k)
        color:          root.hovered || root.activeFocus ? Theme.fieldHover : Theme.fieldFill
        border.width:   1
        border.color:   root.invalid ? Theme.warning : root.changed ? Theme.telemetryAccent : Theme.fieldEdge
        FocusRing { shown: root.activeFocus }
    }
    Text {
        id:                     unitText
        anchors.right:          parent.right
        anchors.rightMargin:    Math.round(12 * root._k)
        anchors.verticalCenter: parent.verticalCenter
        visible:                root.units !== ""
        text:                   root.units
        color:                  Theme.textOnGlassQuiet
        font.family:            Theme.fontFamilyUi
        font.pixelSize:         Math.round(13 * root._k)
    }
}
