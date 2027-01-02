import QtQuick
import QtQuick.Shapes

import QGroundControl
import QGroundControl.Controls

import "MotorLayout.js" as MotorLayout

/// Plan view of an ArduCopter frame, nose up, all frames drawn with the same line. Numbers and directions of the
/// motors are shown only where the app knows them (MotorLayout.js: most quads), otherwise nothing is claimed.
Item {
    id: root

    /// FRAME_CLASS and FRAME_TYPE of ArduCopter; -1: the usual shape of the class
    property int    frameClass: 0
    property int    frameType:  -1
    /// Shown in place of a shape that the app does not know
    property string typeName
    /// Large drawing: with motor numbers and the direction of rotation
    property bool   detailed:   false
    /// The numbers and directions of this frame are known
    readonly property bool motorsKnown: _frame.rotors.some(rotor => rotor.n > 0)

    /// FRAME_TYPE values of a quad with known motors
    readonly property var  knownQuadTypes: Object.keys(MotorLayout.quadTypes).map(Number)

    readonly property real _s:      Math.min(width, height) / 200
    readonly property var  _frame:  _frameOf(frameClass, frameType)

    function _at(angles, radius, disc) {
        return angles.map(angle => {
            const a = angle * Math.PI / 180
            return { x: Math.sin(a) * radius, y: -Math.cos(a) * radius, r: disc, n: 0, ccw: null }
        })
    }
    /// Arms at equal angles: one points forward (Plus), or two stand left and right of the nose (the X types)
    function _ring(count, radius, disc, type, coax) {
        if (![-1, 0, 1, 12, 13, 14].includes(type)) {
            return _unknown()
        }
        const first = type === 0 ? 0 : 180 / count
        return { rotors: _at(Array.from({ length: count }, (none, i) => first + 360 * i / count), radius, disc), coax: coax, text: "" }
    }
    function _quad(type) {
        const layout = MotorLayout.quadTypes[type === -1 ? 1 : type]
        if (layout) {
            const rotors = _at(layout.map(motor => motor[0]), 64, 34)
            // Without a type only the shape is meant
            return { rotors: type === -1 ? rotors : rotors.map((rotor, i) => Object.assign(rotor, { n: i + 1, ccw: layout[i][1] })), coax: false, text: "" }
        }
        // V-Tail and A-Tail
        return type === 4 || type === 5 ? { rotors: _at([60, -60, 160, -160], 66, 24), coax: false, text: "" } : _unknown()
    }
    function _unknown() {
        return { rotors: [], coax: false, text: typeName !== "" ? typeName : "?" }
    }
    function _frameOf(id, type) {
        switch (id) {
        case 1:  return _quad(type)
        case 2:  return _ring(6, 68, 29, type, false)
        case 3:  return _ring(8, 74, 25, type, false)
        // Two motors on each of four arms; V and H have the arms of an X
        case 4:  return _ring(4, 64, 34, type === 2 || type === 3 ? 1 : type, true)
        case 5:  return { rotors: _at([60, -60, 180], 62, 34),              coax: true,  text: "" }     // Y6
        case 7:  return { rotors: _at([60, -60, 180], 62, 34),              coax: false, text: "" }     // Tri
        case 8:  return { rotors: _at([0], 0, 62),                          coax: false, text: "" }     // SingleCopter
        case 9:  return { rotors: _at([0], 0, 62),                          coax: true,  text: "" }     // CoaxCopter
        case 10: return { rotors: _at([-90, 90], 58, 38),                   coax: false, text: "" }     // BiCopter
        case 11: return { rotors: _at([0, 180], 46, 50),                    coax: false, text: "" }     // Heli Dual, tandem
        case 12: return _ring(6, 68, 27, type, true)                                                    // DodecaHexa
        case 13: return { rotors: _at([0, 90, 180, 270], 60, 38),           coax: false, text: "" }     // HeliQuad
        case 14: return _ring(10, 76, 20, type, false)                                                  // Deca
        default: return { rotors: [],                                       coax: false, text: "Lua" }  // set up by a script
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
            height:             Math.max(1.5, 3 * root._s)
            color:              Theme.frameLine
            transformOrigin:    Item.Left
            rotation:           Math.atan2(modelData.y, modelData.x) * 180 / Math.PI
        }
    }

    Repeater {
        model: root._frame.rotors

        Rectangle {     // rotor disc, a second ring for two rotors on one arm
            id: disc
            required property var modelData

            width:          modelData.r * 2 * root._s
            height:         width
            radius:         width / 2
            x:              root.width / 2 + modelData.x * root._s - radius
            y:              root.height / 2 + modelData.y * root._s - radius
            color:          Theme.frameDisc
            border.width:   Math.max(1, 1.5 * root._s)
            border.color:   Theme.frameLine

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
            Shape {
                anchors.fill:           parent
                visible:                root.detailed && disc.modelData.ccw !== null
                preferredRendererType:  Shape.CurveRenderer
                ShapePath {
                    strokeColor:    Theme.textPrimary
                    strokeWidth:    Math.max(1, 1.5 * root._s)
                    fillColor:      "transparent"
                    joinStyle:      ShapePath.MiterJoin
                    PathSvg { path: MotorLayout.spinPath(disc.width / 2, disc.height / 2, disc.width * 0.39, disc.modelData.ccw === true) }
                }
            }
            Rectangle {
                anchors.centerIn:   parent
                visible:            root.detailed && disc.modelData.n > 0
                width:              Math.max(ScreenTools.defaultFontPixelHeight * 1.5, 26 * root._s)
                height:             width
                radius:             width / 2
                color:              Theme.knobFill
                border.width:       1
                border.color:       Theme.textPrimary
                Text {
                    objectName:         "motorNumber"
                    anchors.centerIn:   parent
                    text:               "M" + disc.modelData.n
                    color:              Theme.textPrimary
                    font.family:        Theme.fontFamilyUi
                    font.pixelSize:     Math.round(parent.width * 0.42)
                    font.weight:        Font.DemiBold
                }
            }
        }
    }

    // The nose
    Dart {
        visible:            root._frame.rotors.length > 0
        anchors.centerIn:   parent
        height:             Math.round(30 * root._s)
        rotation:           -90
    }

    Text {
        visible:                root._frame.text !== ""
        anchors.centerIn:       parent
        width:                  parent.width * 0.9
        horizontalAlignment:    Text.AlignHCenter
        text:                   root._frame.text
        color:                  Theme.textOnGlass
        elide:                  Text.ElideRight
        font.family:            Theme.fontFamilyUi
        font.pixelSize:         Math.max(10, Math.round(30 * root._s))
        font.weight:            Font.DemiBold
    }
}
