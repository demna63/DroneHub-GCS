import QtQuick

import QGroundControl
import QGroundControl.Controls

import Custom

/// Parameter of the Actuators page, staged: a list, a flag, a number, or text when it is read-only.
Loader {
    id: loader
    property var fact

    readonly property var  _stage:      QGroundControl.corePlugin.stagedParameters
    /// Some flags are one bit, or the sign, of a parameter (FactBitset, FactFloatAsBool): that one is staged
    readonly property var  _param:      fact && fact.sourceFact ? fact.sourceFact : fact
    readonly property int  _bit:        fact && fact.sourceBit !== undefined ? fact.sourceBit : -1
    readonly property bool _derived:    !!fact && _param !== fact
    readonly property var  _value:      { void(_stage.revision); return _param ? (void(_param.value), _stage.value(_param)) : undefined }
    /// What the vehicle has confirmed: the Fact can hold a new value before the vehicle answers
    readonly property var  _vehicleValue: { void(_stage.revision); return _param ? (void(_param.value), _stage.vehicleValue(_param)) : undefined }
    readonly property bool _changed:    { void(_stage.revision); return _param ? _stage.contains(_param) : false }
    readonly property real _k:          ScreenTools.defaultFontPixelHeight / 16

    Component {
        id: choice
        QGCComboBox {
            id:             combo
            enabled:        !loader._stage.writing
            model:          loader.fact ? loader.fact.enumStrings : []
            sizeToContents: true
            currentIndex:   _index()
            function _index() { return loader.fact ? Array.from(loader.fact.enumValues).findIndex(value => value == loader._value) : -1 }
            function _rebind() { Qt.callLater(() => { combo.currentIndex = Qt.binding(() => combo._index()) }) }
            onModelChanged: _rebind()
            onActivated:    (index) => { loader._stage.set(loader.fact, loader.fact.enumValues[index]); _rebind() }
            Component.onCompleted: void(loader.fact.enumIndex)

            Rectangle {     // waits to be written
                anchors.fill:   parent
                visible:        loader._changed
                radius:         Math.round(13 * loader._k)
                color:          "transparent"
                border.width:   1
                border.color:   Theme.telemetryAccent
            }
        }
    }
    Component {
        id: flag
        ToggleButton {
            on:         loader._bit >= 0 ? (loader._value & (1 << loader._bit)) !== 0 : loader._derived ? loader._value > 0 : !!loader._value
            changed:    loader._changed && (loader._bit >= 0 ? ((loader._value ^ loader._vehicleValue) & (1 << loader._bit)) !== 0
                                            : loader._derived ? (loader._value > 0) !== (loader._vehicleValue > 0) : true)
            enabled:    !loader._stage.writing
            onClicked: {
                const now = loader._value
                loader._stage.set(loader._param, loader._bit >= 0 ? now ^ (1 << loader._bit) : loader._derived ? (on ? -Math.abs(now) : Math.abs(now)) : !on)
            }
        }
    }
    Component {
        id: number
        ParamCell { implicitWidth: Math.round(96 * _k); fact: loader.fact }
    }
    Component {
        id: readOnly
        QGCLabel { text: loader.fact.valueString }
    }
    Component {
        id: notAvailable
        QGCLabel { text: qsTr("(Param not available)") }
    }

    sourceComponent: !fact ? notAvailable : fact.enumStrings.length > 0 ? choice : fact.readOnly ? readOnly : fact.typeIsBool ? flag : number
}
