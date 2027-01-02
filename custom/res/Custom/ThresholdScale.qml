import QtQuick

import QGroundControl
import QGroundControl.Controls

/// Horizontal scale with the measured value and draggable thresholds. A move stages the parameter
/// (StagedParameters); nothing is sent. Arrow keys move a focused handle by one step.
/// A handle is white while it stands where the vehicle has it. Moved, it turns teal and a small ring
/// stays at the vehicle's value until the change is written or dropped.
Item {
    id: root

    property real   from:       0
    property real   to:         1
    property string unit
    property int    decimals:   1
    /// Measured value, NaN without one
    property real   current:    NaN
    /// Lowest first: [{ fact, label, factor, step, zone }]. Scale value = parameter value × factor;
    /// step is in parameter units; zone colours the bar below the handle. A parameter at 0 or less is
    /// off and has no handle. Keep the array constant while the user drags.
    property var    handles:    []
    /// Colour of the bar above the last handle
    property color  topZone:    Theme.holdFill

    readonly property var  stage:   QGroundControl.corePlugin.stagedParameters
    readonly property real _k:      ScreenTools.defaultFontPixelHeight / 16
    readonly property real _left:   Math.round(24 * _k)
    readonly property real _span:   Math.max(1, width - _left * 2)
    readonly property real _barY:   Math.round((_levels * 46 + 26) * _k)
    /// Room that a label needs: translated names can be long
    readonly property real _labelWidth: Math.max(116 * _k, ...handles.map(handle => labelMetrics.advanceWidth(handle.label) + 14 * _k))

    /// Scale values in handle order; NaN = off
    readonly property var _values: {
        void(stage.revision)
        return handles.map(handle => {
            const v = Number((void(handle.fact.value), stage.value(handle.fact)))
            return v > 0 ? v * handle.factor : NaN
        })
    }
    /// Close labels go one level up each
    readonly property var _rows: {
        const order = _values.map((v, i) => i).filter(i => !isNaN(_values[i])).sort((a, b) => _values[a] - _values[b])
        const rows = _values.map(() => 0)
        const lastX = []
        for (const i of order) {
            const x = _x(_values[i])
            let row = 0
            while (lastX[row] !== undefined && x - lastX[row] < _labelWidth) {
                row++
            }
            lastX[row] = x
            rows[i] = row
        }
        return rows
    }
    // Room for a second level is always there, so the page does not jump during a drag
    readonly property int _levels: Math.max(handles.length > 1 ? 2 : 1, ..._rows.map(row => row + 1))

    FontMetrics {
        id:             labelMetrics
        font.family:    Theme.fontFamilyUi
        font.pixelSize: Math.round(13 * root._k)
    }

    implicitHeight: _barY + Math.round((isNaN(current) ? 46 : 86) * _k)

    function _x(v) {
        return _left + Math.max(0, Math.min(1, (v - from) / (to - from))) * _span
    }

    /// Label of a handle, from the handle: in the middle, or aside where the line of a higher label would cross the text
    function _labelX(index, labelWidth) {
        const own = _x(_values[index])
        const gap = Math.round(7 * _k)
        let place = -labelWidth / 2
        for (let i = 0; i < handles.length; i++) {
            if (_rows[i] > _rows[index]) {
                const line = _x(_values[i]) - own
                place = line >= 0 ? Math.min(place, line - gap - labelWidth) : Math.max(place, line + gap)
            }
        }
        return place
    }

    function _move(index, scaleValue) {
        const handle = handles[index]
        let low = Math.max(from, handle.fact.min * handle.factor)
        let high = Math.min(to, handle.fact.max * handle.factor)
        const gap = handle.step * handle.factor
        // Zero switches a parameter off and takes its handle away: that is typed, never dragged
        if (low <= 0) {
            low = gap
        }
        // Thresholds must not cross
        for (let i = 0; i < handles.length; i++) {
            if (i < index && !isNaN(_values[i])) {
                low = Math.max(low, _values[i] + gap)
            } else if (i > index && !isNaN(_values[i])) {
                high = Math.min(high, _values[i] - gap)
            }
        }
        if (low <= high) {
            const v = Math.max(low, Math.min(high, scaleValue)) / handle.factor
            stage.set(handle.fact, (Math.round(v / handle.step) * handle.step).toFixed(6))
        }
    }

    // ---- zones
    Item {
        x:      root._left
        y:      root._barY
        width:  root._span
        height: Math.round(16 * root._k)

        Repeater {
            model: {
                const on = root.handles.map((handle, i) => ({ v: root._values[i], zone: handle.zone }))
                                       .filter(entry => !isNaN(entry.v)).sort((a, b) => a.v - b.v)
                const list = []
                let start = root.from
                for (const entry of on) {
                    list.push({ a: start, b: Math.max(start, Math.min(root.to, entry.v)), zone: entry.zone })
                    start = list[list.length - 1].b
                }
                list.push({ a: start, b: root.to, zone: root.topZone })
                return list
            }
            Rectangle {
                required property var modelData
                x:      root._x(modelData.a) - root._left
                width:  Math.max(0, root._x(modelData.b) - root._x(modelData.a) - 2)
                height: parent.height
                radius: Math.round(4 * root._k)
                color:  modelData.zone
            }
        }
    }

    // ---- ticks
    Repeater {
        model: {
            const rough = (root.to - root.from) / Math.max(3, root._span / (76 * root._k))
            const power = Math.pow(10, Math.floor(Math.log10(rough)))
            const step = [1, 2, 5, 10].map(m => m * power).find(s => s >= rough)
            const list = []
            for (let i = Math.ceil(root.from / step - 1e-6); i * step <= root.to + 1e-6; i++) {
                list.push({ v: i * step, text: (i * step).toFixed(step < 1 ? 1 : 0) })
            }
            return list
        }
        Item {
            required property var modelData
            x: root._x(modelData.v)
            y: root._barY + Math.round(22 * root._k)
            Rectangle {
                width:  1
                height: Math.round(5 * root._k)
                color:  Theme.scaleTick
            }
            Text {
                y:              Math.round(6 * root._k)
                x:              -width / 2
                text:           modelData.text
                color:          Theme.textOnGlassQuiet
                font.family:    Theme.fontFamilyUi
                font.pixelSize: Math.round(12.5 * root._k)
            }
        }
    }

    // ---- measured value
    Item {
        visible:    !isNaN(root.current)
        x:          isNaN(root.current) ? 0 : root._x(root.current)
        y:          root._barY + Math.round(48 * root._k)

        Rectangle {
            width:      Math.round(11 * root._k)
            height:     width
            x:          -width / 2
            y:          Math.round(1 * root._k)
            rotation:   45
            color:      Theme.textPrimary
        }
        Rectangle {
            // Stays inside the scale; the tip keeps the exact place
            x:      Math.max(-parent.x, Math.min(root.width - parent.x - width, -width / 2))
            y:      Math.round(5 * root._k)
            width:  nowText.implicitWidth + Math.round(22 * root._k)
            height: Math.round(28 * root._k)
            radius: Math.round(9 * root._k)
            color:  Theme.textPrimary
            Text {
                id:                 nowText
                anchors.centerIn:   parent
                text:               isNaN(root.current) ? "" : qsTr("now %1").arg(root.current.toFixed(root.decimals) + " " + root.unit)
                color:              Theme.bgBase
                font.family:        Theme.fontFamilyUi
                font.pixelSize:     Math.round(14 * root._k)
                font.weight:        Font.DemiBold
            }
        }
    }
    Rectangle {
        visible:    !isNaN(root.current)
        x:          isNaN(root.current) ? 0 : root._x(root.current) - width / 2
        y:          root._barY - Math.round(3 * root._k)
        width:      Math.max(2, Math.round(2 * root._k))
        height:     Math.round(50 * root._k)
        color:      Theme.textPrimary
    }

    // ---- where the vehicle still has a moved threshold
    Repeater {
        model: root.handles.length

        Rectangle {
            required property int index
            readonly property var  handle:  root.handles[index]
            /// What it has confirmed: the Fact can hold the new value before the vehicle answers
            readonly property real v:       (void(root.stage.revision), void(handle.fact.value), Number(root.stage.vehicleValue(handle.fact))) * handle.factor
            objectName:     "was" + index
            visible:        (void(root.stage.revision), root.stage.contains(handle.fact)) && v > 0
            width:          Math.round(12 * root._k)
            height:         width
            radius:         width / 2
            x:              visible ? root._x(v) - width / 2 : 0
            y:              root._barY + Math.round(8 * root._k) - height / 2
            color:          Theme.knobFill
            border.width:   Math.max(1, Math.round(1.6 * root._k))
            border.color:   Theme.textPrimary
        }
    }

    // ---- handles
    Repeater {
        model: root.handles.length

        Item {
            id: handleItem
            required property int index
            readonly property var  handle:  root.handles[index]
            readonly property real v:       index < root._values.length ? root._values[index] : NaN
            readonly property int  row:     index < root._rows.length ? root._rows[index] : 0
            readonly property real knobY:   root._barY + Math.round(8 * root._k)
            readonly property bool staged:  { void(root.stage.revision); return root.stage.contains(handle.fact) }
            readonly property color tone:   staged ? Theme.telemetryAccent : Theme.textPrimary
            /// The ring is for the keyboard: a press takes the focus too, but the pointer shows the place itself
            property bool byPointer:        false

            visible:            !isNaN(v)
            x:                  isNaN(v) ? 0 : root._x(v)
            z:                  area.pressed ? 2 : 1
            objectName:         "handle" + index
            activeFocusOnTab:   visible && root.enabled
            onActiveFocusChanged: if (!activeFocus) { byPointer = false }
            Keys.onLeftPressed:  _step(-1)
            Keys.onRightPressed: _step(1)
            function _step(steps) {
                byPointer = false
                root._move(index, v + steps * handle.step * handle.factor)
            }
            Accessible.role:    Accessible.Slider
            Accessible.name:    handle.label

            Column {
                id:     label
                y:      Math.round((root._levels - 1 - handleItem.row) * 46 * root._k)
                x:      Math.max(-handleItem.x, Math.min(root.width - handleItem.x - width, root._labelX(handleItem.index, width)))
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text:           handleItem.handle.label
                    color:          Theme.textOnGlassStrong
                    font.family:    Theme.fontFamilyUi
                    font.pixelSize: Math.round(13 * root._k)
                }
                Text {
                    // Above its line, also when the name had to go aside
                    x:              Math.max(0, Math.min(label.width - width, -label.x - width / 2))
                    text:           isNaN(handleItem.v) ? "" : handleItem.v.toFixed(root.decimals) + " " + root.unit
                    color:          handleItem.tone
                    font.family:    Theme.fontFamilyUi
                    font.pixelSize: Math.round(17 * root._k)
                    font.weight:    Font.DemiBold
                }
            }
            Rectangle {
                x:      -width / 2
                y:      label.y + label.height + Math.round(2 * root._k)
                width:  Math.max(1, Math.round(1.5 * root._k))
                height: Math.max(0, handleItem.knobY - y)
                color:  handleItem.tone
            }
            Rectangle {
                width:          Math.round((area.pressed ? 28 : area.containsMouse && area.enabled ? 26 : 24) * root._k)
                Behavior on width { NumberAnimation { duration: Theme.motionHover; easing.type: Easing.OutCubic } }
                height:         width
                radius:         width / 2
                x:              -width / 2
                y:              handleItem.knobY - height / 2
                color:          Theme.knobFill
                border.width:   Math.max(2, Math.round(2.4 * root._k))
                border.color:   handleItem.tone
                FocusRing { shown: handleItem.activeFocus && !handleItem.byPointer }

                Row {
                    anchors.centerIn:   parent
                    spacing:            Math.round(3 * root._k)
                    Repeater {
                        model: 2
                        Rectangle {
                            width:  Math.max(1, Math.round(1.6 * root._k))
                            height: Math.round(8 * root._k)
                            color:  handleItem.tone
                        }
                    }
                }
            }
            MouseArea {
                id:                 area
                width:              Math.round(44 * root._k)
                height:             width
                x:                  -width / 2
                y:                  handleItem.knobY - height / 2
                enabled:            !root.stage.writing
                preventStealing:    true
                hoverEnabled:       !ScreenTools.isMobile
                cursorShape:        Qt.SizeHorCursor
                property real grab:     0
                property real pressX:   0
                property bool moving:   false
                onPressed:          (mouse) => {
                    pressX = mapToItem(root, mouse.x, 0).x
                    // Close handles overlap: the press belongs to the nearest one
                    const own = Math.abs(pressX - handleItem.x)
                    if (root._values.some(v => !isNaN(v) && Math.abs(pressX - root._x(v)) < own)) {
                        mouse.accepted = false
                        return
                    }
                    moving = false
                    handleItem.byPointer = true
                    handleItem.forceActiveFocus()
                }
                onPositionChanged:  (mouse) => {
                    if (!pressed) {
                        return
                    }
                    const at = mapToItem(root, mouse.x, 0).x
                    // A press that shakes, or goes up and down, is no move: it would round the value to a step
                    if (!moving && Math.abs(at - pressX) > 4 * root._k) {
                        moving = true
                        // Starts from the edge of that slack, so the handle does not jump
                        grab = pressX + Math.sign(at - pressX) * 4 * root._k - handleItem.x
                    }
                    if (moving) {
                        root._move(handleItem.index, root.from + (at - grab - root._left) / root._span * (root.to - root.from))
                    }
                }
            }
        }
    }
}
