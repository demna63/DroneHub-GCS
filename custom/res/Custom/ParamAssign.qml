import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// The channel that carries a function (an RC switch, a servo output): each channel has a parameter that
/// holds its function. A new choice stages the function on that channel and clears it on the old one;
/// what the chosen channel did before shows in the list of changes.
ParamRow {
    id: root

    required property var       panel           ///< FactPanelController of the page
    required property string    paramTemplate   ///< "RC#_OPTION"
    required property int       functionValue
    property int                firstChannel:   1
    property int                lastChannel:    32
    /// Channel in use with the staged changes, 0 = none
    readonly property int       channel: {
        void(stage.revision)
        for (const n of _channels) {
            const candidate = _fact(n)
            if (void(candidate.value), Number(stage.value(candidate)) === functionValue) {
                return n
            }
        }
        return 0
    }
    readonly property var       _channels: {
        const list = []
        for (let n = firstChannel; n <= lastChannel; n++) {
            if (_fact(n)) {
                list.push(n)
            }
        }
        return list
    }

    visible:    _channels.length > 0
    fact:       channel > 0 ? _fact(channel) : null

    function _fact(n) {
        const name = paramTemplate.replace("#", n)
        return panel.parameterExists(-1, name) ? panel.getParameterFact(-1, name, false) : null
    }
    function focusInput() { combo.forceActiveFocus() }
    function _index() { return _channels.indexOf(channel) + 1 }

    QGCComboBox {
        id:                     combo
        Layout.preferredWidth:  Math.round(240 * root._k)
        leftPadding:            Math.round(14 * root._k)
        enabled:                !root.stage.writing
        model:                  [qsTr("None")].concat(root._channels.map(n => qsTr("Channel %1").arg(n)))
        currentIndex:           root._index()
        onActivated: (index) => {
            const chosen = index > 0 ? root._channels[index - 1] : 0
            root.error = ""
            for (const n of root._channels) {
                const candidate = root._fact(n)
                const has = Number(root.stage.value(candidate)) === root.functionValue
                if (n === chosen ? !has : has) {
                    root.error = root.stage.set(candidate, n === chosen ? root.functionValue : 0) || root.error
                }
            }
            Qt.callLater(() => { combo.currentIndex = Qt.binding(() => root._index()) })
        }
        Accessible.name:        root.label
    }
}
