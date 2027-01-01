.pragma library

/// Where the motors of a multirotor are and how they turn, from its parameters.

// ArduPilot quads, FRAME_CLASS 1, by FRAME_TYPE (AP_MotorsMatrix::setup_quad_matrix):
// [angle from the nose, clockwise is positive; turns counter-clockwise] for motor 1 to 4.
// The order of the motors differs between the X types, so a type that is not here has no numbers.
const _x = [[45, true], [-135, true], [-45, false], [135, false]]
const _turned = layout => layout.map(motor => [motor[0], !motor[1]])
const _betaflight = [[135, false], [45, true], [-135, true], [-45, false]]
const _plus = [[90, true], [-90, true], [0, false], [180, false]]
const quadTypes = {
    0:  _plus,
    1:  _x,
    2:  _x,                     // V
    3:  _turned(_x),            // H
    6:  _turned(_plus),
    12: _betaflight,
    13: [[45, true], [-45, false], [-135, true], [135, false]],     // DJI
    14: [[45, true], [135, false], [-135, true], [-45, false]],     // clockwise from the front right
    18: _turned(_betaflight)
}

/// param(name) returns the raw value, NaN when the vehicle does not have it.
/// [{ n, x, y, ccw }]: x to the right, y to the back, any scale; ccw null when unknown. Empty when unknown.
function read(px4, param) {
    const list = []
    if (px4) {
        const count = param("CA_ROTOR_COUNT")
        for (let i = 0; i < count && i < 12; i++) {
            const forward = param("CA_ROTOR" + i + "_PX"), right = param("CA_ROTOR" + i + "_PY"), moment = param("CA_ROTOR" + i + "_KM")
            if (isNaN(forward) || isNaN(right)) {
                return []
            }
            // A positive moment coefficient is a counter-clockwise rotor
            list.push({ n: i + 1, x: right, y: -forward, ccw: isNaN(moment) || moment === 0 ? null : moment > 0 })
        }
        return list
    }
    if (param("FRAME_CLASS") !== 1) {
        return list
    }
    const layout = quadTypes[param("FRAME_TYPE")] || []
    layout.forEach((motor, i) => {
        const angle = motor[0] * Math.PI / 180
        list.push({ n: i + 1, x: Math.sin(angle), y: -Math.cos(angle), ccw: motor[1] })
    })
    return list
}

/// SVG path of two arcs with arrow heads on a propeller disc, showing the direction of rotation
function spinPath(cx, cy, r, ccw) {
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
