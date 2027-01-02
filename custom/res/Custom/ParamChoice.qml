import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// Choice of a staged parameter.
ParamRow {
    id: root

    function focusInput() { combo.forceActiveFocus() }

    function _index() {
        if (fact && value !== undefined) {
            for (let i = 0; i < fact.enumValues.length; i++) {
                if (fact.enumValues[i] == value) {
                    return i
                }
            }
        }
        return -1
    }
    function _rebind() {
        Qt.callLater(() => { combo.currentIndex = Qt.binding(() => root._index()) })
    }

    QGCComboBox {
        id:                     combo
        // Room for the whole name of the choice
        Layout.preferredWidth:  Math.round(Math.max(240 * root._k, Math.min(440 * root._k, implicitWidth)))
        // Under its name on a narrow page it gives way, so that the page does not get wider than the window
        Layout.fillWidth:       root.columns === 1
        Layout.maximumWidth:    Layout.preferredWidth
        Layout.minimumWidth:    root.columns === 1 ? Math.round(120 * root._k) : -1
        leftPadding:            Math.round(14 * root._k)
        enabled:                !root.stage.writing
        model:                  root.fact ? root.fact.enumStrings : []
        currentIndex:           root._index()
        // The model resets the index
        onModelChanged:         root._rebind()
        onActivated:            (index) => {
            root.error = root.stage.set(root.fact, root.fact.enumValues[index])
            root._rebind()
        }
        // enumIndex adds an "Unknown" entry when the vehicle holds a value that is not in the list
        Component.onCompleted:  if (root.fact) { void(root.fact.enumIndex) }
        Accessible.name:        root.label

        StagedEdge { visible: root.staged }
    }
}
