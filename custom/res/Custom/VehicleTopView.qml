import QtQuick
import QtQuick.Shapes

import QGroundControl
import QGroundControl.Controls
import QGroundControl.FactControls

import "MotorLayout.js" as MotorLayout

/// The vehicle from above, nose up, with the parts that have a setup page. Read-only.
/// Multirotors are drawn from their parameters: PX4 rotor geometry (CA_ROTORn_*), or the
/// ArduPilot quad layouts (MotorLayout.js). Any other frame gets its motors without
/// numbers; planes, rovers and boats get an outline.
Item {
    id: view

    property var    vehicle:        null
    /// Part under the pointer or picked in the list: "sensors", "motors", "esc", "power", "radio", "gimbal", "airframe"
    property string highlighted:    ""
    /// Parts that still need setup, same names
    property var    pending:        []
    /// Small parts that are drawn only when asked for: "esc", "radio" and "gimbal", multirotors only
    property var    details:        []
    /// Motors found in the parameters or implied by the vehicle type; 0 when it is not a multirotor
    readonly property int motorCount: _multirotor ? _motors.length : 0
    /// Letters of ArduPilot's motor test beside the numbers: A is the first motor clockwise from the nose
    property bool   testLetters:    false
    signal partClicked(string part)
    signal partHovered(string part)

    readonly property real _r:      Math.min(width, height) / 2
    readonly property real _u:      _r / 200        // drawing unit
    readonly property real _cx:     width / 2
    readonly property real _cy:     height / 2
    /// [{ n, x, y, ccw }] in units of the view, n = 0 without a known number, ccw null when unknown
    property var    _motors:        []
    property Item   _under:         null    // part area with the pointer
    readonly property bool _multirotor: !!vehicle && vehicle.multiRotor
    readonly property real _disc: {
        let gap = 400
        for (let i = 0; i < _motors.length; i++) {
            for (let j = i + 1; j < _motors.length; j++) {
                const d = Math.hypot(_motors[i].x - _motors[j].x, _motors[i].y - _motors[j].y)
                if (d > 1) {
                    gap = Math.min(gap, d)
                }
            }
        }
        return Math.max(20, Math.min(62, gap * 0.45))
    }

    function _color(part) {
        return highlighted === part ? Theme.telemetryAccent : pending.includes(part) ? Theme.warning : Theme.textPrimary
    }

    Loader {
        active:             !!view.vehicle && view._multirotor && view.vehicle.parameterManager.parametersReady
        sourceComponent:    Component { FactPanelController { } }
        onLoaded:           view._readFrame(item)
    }
    onVehicleChanged: if (!vehicle) { _motors = [] }

    function _param(controller, name) {
        return controller.parameterExists(-1, name) ? Number(controller.getParameterFact(-1, name, false).rawValue) : NaN
    }

    function _readFrame(controller) {
        const list = MotorLayout.read(vehicle.px4Firmware, name => _param(controller, name))
        if (list.length === 0) {
            const count = Math.max(3, Math.min(12, vehicle.motorCount > 0 ? vehicle.motorCount : 4))
            for (let i = 0; i < count; i++) {
                const a = Math.PI * 2 * (i + 0.5) / count
                list.push({ n: 0, x: Math.sin(a), y: -Math.cos(a), ccw: null })
            }
        }
        let far = 0
        for (const m of list) {
            far = Math.max(far, Math.hypot(m.x, m.y))
        }
        const scale = far > 0 ? 140 / far : 0
        const turn = m => (Math.atan2(m.x, -m.y) * 180 / Math.PI + 359.99) % 360    // just before the nose counts as last
        const order = list.slice().sort((a, b) => (turn(a) + 0.01) % 360 - (turn(b) + 0.01) % 360)
        _motors = list.map(m => ({ n: m.n, x: m.x * scale, y: m.y * scale, ccw: m.ccw, letter: String.fromCharCode(65 + order.indexOf(m)) }))
    }

    function _armsPath() {
        let d = ""
        for (const m of _motors) {
            const len = Math.hypot(m.x, m.y)
            if (len < 40) {
                continue
            }
            d += `M${_cx + m.x / len * 24 * _u} ${_cy + m.y / len * 24 * _u}L${_cx + m.x * (len - 14) / len * _u} ${_cy + m.y * (len - 14) / len * _u}`
        }
        return d === "" ? "M0 0" : d
    }

    /// Two arcs with arrow heads on the propeller disc, showing the direction of rotation
    function _spinPath(cx, cy, r, ccw) {
        let d = ""
        const h = Math.max(3, r * 0.1)
        for (const start of [20, 200]) {
            const a0 = start * Math.PI / 180, a1 = (start + 62) * Math.PI / 180
            const from = ccw ? a1 : a0, to = ccw ? a0 : a1
            const x1 = cx + r * Math.sin(to), y1 = cy - r * Math.cos(to)
            d += `M${cx + r * Math.sin(from)} ${cy - r * Math.cos(from)}A${r} ${r} 0 0 ${ccw ? 0 : 1} ${x1} ${y1}`
            // Tangent at the end of the arc
            const t = ccw ? to + Math.PI : to
            const tx = Math.cos(t), ty = Math.sin(t)
            d += `M${x1 - tx * h - ty * h} ${y1 - ty * h + tx * h}L${x1} ${y1}L${x1 - tx * h + ty * h} ${y1 - ty * h - tx * h}`
        }
        return d
    }

    /// Short pieces in the middle of the arms
    function _escPath() {
        let d = ""
        for (const m of _motors) {
            d += `M${_cx + m.x * 0.48 * _u} ${_cy + m.y * 0.48 * _u}L${_cx + m.x * 0.58 * _u} ${_cy + m.y * 0.58 * _u}`
        }
        return d === "" ? "M0 0" : d
    }

    component PartArea: MouseArea {
        property string part
        hoverEnabled:   !ScreenTools.isMobile
        cursorShape:    Qt.PointingHandCursor
        onEntered: {
            view._under = this
            view.partHovered(part)
        }
        // Going straight to the next part, that one may report first
        onExited: {
            if (view._under === this) {
                view._under = null
                view.partHovered("")
            }
        }
        onClicked:      view.partClicked(part)
    }

    // ---- arms and discs
    Shape {
        anchors.fill:           parent
        visible:                view._multirotor && view._motors.length > 0
        preferredRendererType:  Shape.CurveRenderer
        ShapePath {
            strokeColor:    view.highlighted === "airframe" ? Theme.telemetryAccent : view.pending.includes("airframe") ? Theme.warning : "#73FFFFFF"
            strokeWidth:    11 * view._u
            fillColor:      "transparent"
            capStyle:       ShapePath.RoundCap
            PathSvg { path: view._armsPath() }
        }
        ShapePath {
            strokeColor:    "#B0121A1C"
            strokeWidth:    5.5 * view._u
            fillColor:      "transparent"
            capStyle:       ShapePath.RoundCap
            PathSvg { path: view._armsPath() }
        }
    }

    Repeater {
        model: view._multirotor ? view._motors : []

        Item {
            id:     motor
            required property var modelData
            readonly property color _tint: view._color("motors")

            width:  view._disc * 2 * view._u
            height: width
            x:      view._cx + modelData.x * view._u - width / 2
            y:      view._cy + modelData.y * view._u - height / 2

            Rectangle {
                anchors.fill:   parent
                radius:         width / 2
                color:          "#0DFFFFFF"
                border.width:   1
                border.color:   Qt.alpha(motor._tint, 0.30)
            }
            Shape {
                anchors.fill:           parent
                visible:                motor.modelData.ccw !== null
                preferredRendererType:  Shape.CurveRenderer
                ShapePath {
                    strokeColor:    Qt.alpha(motor._tint, 0.65)
                    strokeWidth:    Math.max(1, 1.5 * view._u)
                    fillColor:      "transparent"
                    joinStyle:      ShapePath.MiterJoin
                    PathSvg { path: view._spinPath(motor.width / 2, motor.height / 2, motor.width * 0.42, motor.modelData.ccw === true) }
                }
            }
            Rectangle {
                anchors.centerIn:   parent
                width:              Math.max(ScreenTools.defaultFontPixelHeight * 1.5, 38 * view._u)
                height:             width
                radius:             width / 2
                color:              "#D9121A1C"
                border.width:       Math.max(1, 1.7 * view._u)
                border.color:       motor._tint

                Text {
                    anchors.centerIn:   parent
                    visible:            motor.modelData.n > 0
                    text:               view.testLetters ? motor.modelData.letter + "\nM" + motor.modelData.n : "M" + motor.modelData.n
                    horizontalAlignment: Text.AlignHCenter
                    lineHeight:         0.9
                    color:              Theme.textPrimary
                    font.family:        Theme.fontFamilyUi
                    font.pixelSize:     Math.round(parent.width * 0.36)
                    font.weight:        Font.DemiBold
                }
            }
            PartArea {
                anchors.fill:       parent
                part:               "motors"
                // The corners of the square around a disc reach over the ring of the overview
                containmentMask:    QtObject {
                    function contains(point: point): bool {
                        return Math.hypot(point.x - motor.width / 2, point.y - motor.height / 2) <= motor.width / 2
                    }
                }
            }
        }
    }

    // ---- ESCs
    Shape {
        anchors.fill:           parent
        visible:                view._multirotor && view.details.includes("esc") && view._motors.length > 0
        preferredRendererType:  Shape.CurveRenderer
        ShapePath {
            strokeColor:    view._color("esc")
            strokeWidth:    11 * view._u
            fillColor:      "transparent"
            capStyle:       ShapePath.FlatCap
            PathSvg { path: view._escPath() }
        }
    }
    Repeater {
        model: view._multirotor && view.details.includes("esc") ? view._motors : []
        PartArea {
            required property var modelData
            part:   "esc"
            width:  24 * view._u
            height: width
            x:      view._cx + modelData.x * 0.53 * view._u - width / 2
            y:      view._cy + modelData.y * 0.53 * view._u - height / 2
        }
    }

    // ---- antennas of the radio, behind the body
    Shape {
        anchors.fill:           parent
        visible:                view._multirotor && view.details.includes("radio")
        preferredRendererType:  Shape.CurveRenderer
        ShapePath {
            strokeColor:    view._color("radio")
            strokeWidth:    2.4 * view._u
            fillColor:      "transparent"
            capStyle:       ShapePath.RoundCap
            PathSvg {
                path: {
                    const p = (x, y) => (view._cx + x * view._u) + " " + (view._cy + y * view._u)
                    return `M${p(-14, 68)}L${p(-26, 98)}M${p(14, 68)}L${p(26, 98)}`
                }
            }
        }
    }
    PartArea {
        part:       "radio"
        visible:    view._multirotor && view.details.includes(part)
        x:          view._cx - 32 * view._u
        y:          view._cy + 71 * view._u
        width:      64 * view._u
        height:     31 * view._u
    }

    // ---- gimbal in front of the nose
    Rectangle {
        visible:        view._multirotor && view.details.includes("gimbal")
        width:          18 * view._u
        height:         width
        radius:         width / 2
        x:              view._cx - width / 2
        y:              view._cy - 83 * view._u - height / 2
        color:          Qt.alpha(view._color("gimbal"), 0.22)
        border.width:   Math.max(1, 1.8 * view._u)
        border.color:   view._color("gimbal")
        PartArea { anchors.fill: parent; anchors.margins: -5 * view._u; anchors.bottomMargin: 0; part: "gimbal" }
    }

    // ---- wings of a plane or VTOL
    Shape {
        anchors.fill:           parent
        visible:                !!view.vehicle && (view.vehicle.fixedWing || view.vehicle.vtol)
        preferredRendererType:  Shape.CurveRenderer
        ShapePath {
            strokeColor:    view._color("airframe")
            strokeWidth:    1.6 * view._u
            fillColor:      "#26FFFFFF"
            joinStyle:      ShapePath.RoundJoin
            PathSvg {
                path: {
                    const p = (x, y) => (view._cx + x * view._u) + " " + (view._cy + y * view._u)
                    return `M${p(-14, -34)}L${p(-160, 4)}L${p(-160, 26)}L${p(-14, 16)}ZM${p(14, -34)}L${p(160, 4)}L${p(160, 26)}L${p(14, 16)}Z`
                         + `M${p(-8, 92)}L${p(-52, 112)}L${p(-52, 126)}L${p(-8, 118)}ZM${p(8, 92)}L${p(52, 112)}L${p(52, 126)}L${p(8, 118)}Z`
                }
            }
        }
    }

    // ---- body: hull, GPS puck, battery
    Shape {
        anchors.fill:           parent
        preferredRendererType:  Shape.CurveRenderer
        ShapePath {
            strokeColor:    view._color("airframe")
            strokeWidth:    1.7 * view._u
            fillColor:      "#F01B2426"
            PathSvg {
                path: {
                    const long = !!view.vehicle && (view.vehicle.fixedWing || view.vehicle.vtol) ? 48 : 0
                    const p = (x, y) => (view._cx + x * view._u) + " " + (view._cy + y * view._u)
                    return `M${p(0, -74 - long)}C${p(17, -68 - long)} ${p(34, -52)} ${p(34, -26)}L${p(34, 50)}C${p(34, 62)} ${p(26, 70 + long)} ${p(14, 70 + long)}`
                         + `L${p(-14, 70 + long)}C${p(-26, 70 + long)} ${p(-34, 62)} ${p(-34, 50)}L${p(-34, -26)}C${p(-34, -52)} ${p(-17, -68 - long)} ${p(0, -74 - long)}Z`
                }
            }
        }
    }
    PartArea {
        part:   "airframe"
        x:      view._cx - 34 * view._u
        y:      view._cy - 74 * view._u
        width:  68 * view._u
        height: 144 * view._u
    }
    Rectangle {
        width:          32 * view._u
        height:         width
        radius:         width / 2
        x:              view._cx - width / 2
        y:              view._cy - 40 * view._u - height / 2
        color:          Qt.alpha(view._color("sensors"), 0.22)
        border.width:   Math.max(1, 1.8 * view._u)
        border.color:   view._color("sensors")

        Shape {
            anchors.fill:           parent
            preferredRendererType:  Shape.CurveRenderer
            ShapePath {
                strokeColor:    "transparent"
                fillColor:      view._color("sensors")
                PathSvg {
                    path: {
                        const u = view._u, c = 16 * u
                        return `M${c} ${c - 8 * u}L${c + 5 * u} ${c + 6 * u}L${c} ${c + 3 * u}L${c - 5 * u} ${c + 6 * u}Z`
                    }
                }
            }
        }
        PartArea { anchors.fill: parent; anchors.margins: -6 * view._u; part: "sensors" }
    }
    Rectangle {
        width:          46 * view._u
        height:         62 * view._u
        radius:         7 * view._u
        x:              view._cx - width / 2
        y:              view._cy - 8 * view._u
        color:          Qt.alpha(view._color("power"), view.highlighted === "power" ? 0.32 : 0.12)
        border.width:   Math.max(1, 1.5 * view._u)
        border.color:   view._color("power")

        Repeater {
            model: 2
            Rectangle {
                y:      parent.height * (index + 1) / 3
                width:  parent.width
                height: 1
                color:  Qt.alpha(view._color("power"), 0.5)
            }
        }
        PartArea { anchors.fill: parent; part: "power" }
    }
}
