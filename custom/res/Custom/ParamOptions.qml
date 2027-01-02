import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// Choice whose options the page defines: [{ text, value, on }]. `on` marks the current one; an option
/// can stand for a range of values (a time above zero), so it is not found by its value.
ParamRow {
    id: root

    property var    options:    []
    /// The values are raw ones (no unit conversion)
    property bool   raw:        false

    function focusInput() { combo.forceActiveFocus() }
    function _index() { return options.findIndex(option => option.on) }

    // The names came from a group of radio buttons
    Component.onCompleted: label = label.replace(/:$/, "")

    QGCComboBox {
        id:                     combo
        Layout.preferredWidth:  Math.round(Math.max(240 * root._k, Math.min(440 * root._k, implicitWidth)))
        // Under its name it gives way to a narrow page
        Layout.fillWidth:       root.columns === 1
        Layout.maximumWidth:    Layout.preferredWidth
        Layout.minimumWidth:    Math.round(120 * root._k)
        leftPadding:            Math.round(14 * root._k)
        // The longest name keeps off the arrow
        rightPadding:           padding + indicator.width + Math.round(8 * root._k)
        enabled:                !root.stage.writing
        model:                  root.options.map(option => option.text)
        currentIndex:           root._index()
        // The model resets the index
        onModelChanged:         Qt.callLater(() => { combo.currentIndex = Qt.binding(() => root._index()) })
        onActivated:            (index) => {
            const value = root.options[index].value
            root.error = root.raw ? root.stage.setRaw(root.fact, value) : root.stage.set(root.fact, value)
            Qt.callLater(() => { combo.currentIndex = Qt.binding(() => root._index()) })
        }
        Accessible.name:        root.label

        StagedEdge { visible: root.staged }
    }
}
