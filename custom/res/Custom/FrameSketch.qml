import QtQuick

import QGroundControl
import QGroundControl.Controls

/// Plan view of the ArduCopter frame classes that QGroundControl has no picture for.
/// Rotors are grey: the direction of rotation depends on the firmware and is not claimed here.
Item {
    id: root

    /// FRAME_CLASS of ArduCopter
    property int frameClass: 0

    readonly property real _s:      Math.min(width, height) / 200
    readonly property var  _frame:  _frameOf(frameClass)

    function _ring(count, radius, disc) {
        const rotors = []
        for (let i = 0; i < count; i++) {
            const a = 2 * Math.PI * i / count
            rotors.push({ x: Math.sin(a) * radius, y: -Math.cos(a) * radius, r: disc })
        }
        return rotors
    }

    function _frameOf(id) {
        switch (id) {
        case 8:  return { rotors: [{ x: 0, y: 0, r: 62 }],                                   coax: false, text: "" }    // SingleCopter
        case 9:  return { rotors: [{ x: 0, y: 0, r: 62 }],                                   coax: true,  text: "" }    // CoaxCopter
        case 10: return { rotors: [{ x: -58, y: 0, r: 38 }, { x: 58, y: 0, r: 38 }],         coax: false, text: "" }    // BiCopter
        case 11: return { rotors: [{ x: 0, y: -46, r: 50 }, { x: 0, y: 46, r: 50 }],         coax: false, text: "" }    // Heli Dual, tandem
        case 12: return { rotors: _ring(6, 68, 27),                                          coax: true,  text: "" }    // DodecaHexa
        case 13: return { rotors: _ring(4, 60, 38),                                          coax: false, text: "" }    // HeliQuad
        case 14: return { rotors: _ring(10, 76, 20),                                         coax: false, text: "" }    // Deca
        default: return { rotors: [],                                                        coax: false, text: "Lua" } // set up by a script
        }
    }

    Repeater {
        model: root._frame.rotors

        Rectangle {     // arm
            required property var modelData
            readonly property real _length: Math.hypot(modelData.x, modelData.y) * root._s

            visible:            _length > 0
            x:                  root.width / 2
            y:                  root.height / 2 - height / 2
            width:              _length
            height:             Math.max(1, 3 * root._s)
            color:              "#B0FFFFFF"
            transformOrigin:    Item.Left
            rotation:           Math.atan2(modelData.y, modelData.x) * 180 / Math.PI
        }
    }

    Repeater {
        model: root._frame.rotors

        Rectangle {     // rotor disc, a second ring for two rotors on one arm
            required property var modelData

            width:          modelData.r * 2 * root._s
            height:         width
            radius:         width / 2
            x:              root.width / 2 + modelData.x * root._s - radius
            y:              root.height / 2 + modelData.y * root._s - radius
            color:          "#668FA9B2"
            border.width:   Math.max(1, 1.5 * root._s)
            border.color:   "#C8D5DA"

            Rectangle {
                visible:            root._frame.coax
                anchors.centerIn:   parent
                width:              parent.width * 0.72
                height:             width
                radius:             width / 2
                color:              "transparent"
                border.width:       parent.border.width
                border.color:       parent.border.color
            }
        }
    }

    // Body with the nose up
    Rectangle {
        visible:            root._frame.rotors.length > 0
        anchors.centerIn:   parent
        width:              22 * root._s
        height:             width
        rotation:           45
        color:              "white"
    }
    QGCColoredImage {
        visible:            root._frame.rotors.length > 0
        anchors.centerIn:   parent
        width:              16 * root._s
        height:             width
        sourceSize.height:  height
        source:             "/InstrumentValueIcons/arrow-thin-up.svg"
        color:              "#E8502F"
    }

    Rectangle {
        visible:            root._frame.text !== ""
        anchors.centerIn:   parent
        width:              110 * root._s
        height:             70 * root._s
        radius:             14 * root._s
        color:              "transparent"
        border.width:       Math.max(1, 2 * root._s)
        border.color:       "#C8D5DA"

        Text {
            anchors.centerIn:   parent
            text:               root._frame.text
            color:              Theme.textPrimary
            font.family:        ScreenTools.fixedFontFamily
            font.pixelSize:     Math.max(8, Math.round(30 * root._s))
        }
    }
}
