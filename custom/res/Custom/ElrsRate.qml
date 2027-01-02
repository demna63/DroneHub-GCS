import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// In the dialog of a link: whether it goes over ExpressLRS, and at which packet rate. The engine then sends no more than that carries.
/// Shown only with the engine, for nothing else reads it.
ColumnLayout {
    id:                 elrs
    Layout.fillWidth:   true
    visible:            _rates.length > 0
    spacing:            ScreenTools.defaultFontPixelHeight / 4

    required property var config        ///< LinkConfiguration

    readonly property var _state:   QGroundControl.corePlugin.engineState
    readonly property var _rates:   _state ? _state.elrsRates : []

    LabelledComboBox {
        objectName:         "elrsRate"
        Layout.fillWidth:   true
        label:              qsTr("ELRS packet rate")
        model:              [qsTr("Not ELRS")].concat(elrs._rates)
        currentIndex:       elrs.config ? elrs._rates.indexOf(elrs.config.elrsRate) + 1 : 0
        onActivated:        (index) => { elrs.config.elrsRate = index > 0 ? elrs._rates[index - 1] : "" }
    }

    QGCLabel {
        Layout.fillWidth:       true
        Layout.preferredWidth:  1
        wrapMode:               Text.WordWrap
        font.pointSize:         ScreenTools.smallFontPointSize
        visible:                elrs.config ? elrs.config.elrsRate !== "" : false
        text:                   qsTr("As set in the transmitter. The link gets only what ELRS can carry: commands go first, terrain and parameters take longer.")
    }
}
