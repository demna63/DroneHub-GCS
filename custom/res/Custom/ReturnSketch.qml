import QtQuick
import QtQuick.Shapes

import QGroundControl
import QGroundControl.Controls

/// The way home and the fence from the side: climb, flight, stop above home, descent. Heights are to scale with each other, distances
/// are not. White is what is set, teal what waits to be written, amber a return height that the fence does not allow.
Item {
    id: root

    /// Height of the return, 0 or less: it stays at the height where it is
    property real   returnAltitude: 0
    property string returnText
    property bool   returnStaged:   false
    /// Below or above home at the end of the way, "" for nothing
    property string homeText
    property bool   homeStaged:     false
    /// The vehicle comes down above home; otherwise it circles there
    property bool   lands:          true
    /// Limits of the fence, NaN for none
    property real   ceiling:        NaN
    property string ceilingText
    property bool   ceilingStaged:  false
    property real   floorHeight:    NaN
    property string floorText
    property bool   floorStaged:    false
    property string radiusText      ///< "" for no circle
    property bool   radiusStaged:   false

    readonly property real _k:          ScreenTools.defaultFontPixelHeight / 16
    /// No room beside home: its text goes under the drawing
    readonly property bool _narrow:     width < 430 * _k
    readonly property real _ground:     Math.round(160 * _k)
    readonly property real _top:        Math.round(30 * _k)
    readonly property real _home:       Math.round(width / 2)
    readonly property real _wall:       Math.round(Math.min(width * 0.44, 330 * _k))
    readonly property real _start:      _home - _wall * 0.72
    readonly property bool _keeps:      !(returnAltitude > 0)
    readonly property real _highest:    Math.max(1, _keeps ? 0 : returnAltitude, isNaN(ceiling) ? 0 : ceiling, isNaN(floorHeight) ? 0 : floorHeight)
    readonly property real _wayY:       _keeps ? _ground - (_ground - _top) * 0.5 : _y(returnAltitude)
    readonly property bool _overFence:  !isNaN(ceiling) && !_keeps && returnAltitude > ceiling
    readonly property color _wayColor:  _overFence ? Theme.warning : returnStaged ? Theme.telemetryAccent : Theme.textPrimary

    /// The ceiling runs close above the way, through the place of its text
    readonly property bool _textBelow:  !isNaN(ceiling) && !_overFence && _wayY - _y(ceiling) < wayLabel.height + Math.round(14 * _k)

    /// Lines of nearly the same height stay apart from the ground
    function _y(altitude) { return Math.round(_ground - Math.max(0.1, altitude / _highest) * (_ground - _top)) }

    implicitHeight: _ground + Math.round(30 * _k) + (_narrow ? homeLabel.height + Math.round(6 * _k) : 0)

    component Label: Text {
        property bool staged: false
        font.family:    Theme.fontFamilyUi
        font.pixelSize: Math.round(13 * root._k)
        color:          staged ? Theme.telemetryAccent : Theme.textOnGlass
    }
    component Limit: Shape {
        id: limit
        property real fromX
        property real fromY
        property real toX
        property real toY
        property bool staged: false
        anchors.fill:           parent
        preferredRendererType:  Shape.CurveRenderer
        ShapePath {
            strokeColor:    limit.staged ? Theme.telemetryAccent : Theme.scaleTick
            strokeWidth:    Math.max(1, 1.5 * root._k)
            strokeStyle:    ShapePath.DashLine
            dashPattern:    [4, 3]
            fillColor:      "transparent"
            startX:         limit.fromX
            startY:         limit.fromY
            PathLine { x: limit.toX; y: limit.toY }
        }
    }

    Rectangle {
        y:      root._ground
        width:  parent.width
        height: Math.max(1, Math.round(root._k))
        color:  Theme.scaleTick
    }

    // ---- fence
    Limit {
        visible: !isNaN(root.ceiling)
        staged:  root.ceilingStaged
        fromX:   root._home - root._wall
        toX:     root._home + root._wall
        fromY:   visible ? root._y(root.ceiling) : 0
        toY:     fromY
    }
    Label {
        visible: !isNaN(root.ceiling)
        x:       root._home + root._wall - width
        y:       visible ? root._y(root.ceiling) - height - Math.round(3 * root._k) : 0
        text:    root.ceilingText
        staged:  root.ceilingStaged
    }
    Limit {
        visible: root.floorHeight > 0
        staged:  root.floorStaged
        fromX:   root._home - root._wall
        toX:     root._home + root._wall
        fromY:   visible ? root._y(root.floorHeight) : 0
        toY:     fromY
    }
    Label {
        visible: root.floorHeight > 0
        x:       root._home - root._wall + Math.round(6 * root._k)
        y:       visible ? root._y(root.floorHeight) - height - Math.round(2 * root._k) : 0
        text:    root.floorText
        staged:  root.floorStaged
    }
    Repeater {
        model: root.radiusText !== "" ? [-1, 1] : []
        Limit {
            required property int modelData
            staged:  root.radiusStaged
            fromX:   root._home + root._wall * modelData
            toX:     fromX
            fromY:   isNaN(root.ceiling) ? root._top * 0.5 : root._y(root.ceiling)
            toY:     root._ground
        }
    }
    Label {
        visible: root.radiusText !== ""
        x:       root._home + root._wall - width
        y:       root._ground + Math.round(8 * root._k)
        text:    root.radiusText
        staged:  root.radiusStaged
    }

    // ---- the way home
    Shape {
        anchors.fill:           parent
        preferredRendererType:  Shape.CurveRenderer
        ShapePath {
            strokeColor:    root._wayColor
            strokeWidth:    2.5 * root._k
            fillColor:      "transparent"
            capStyle:       ShapePath.RoundCap
            joinStyle:      ShapePath.RoundJoin
            startX:         root._start
            startY:         root._keeps ? root._wayY : root._ground - (root._ground - root._wayY) * 0.45
            PathLine { x: root._start; y: root._wayY }
            PathLine { x: root._home; y: root._wayY }
            PathLine { x: root._home; y: root.lands ? root._ground - Math.round(5 * root._k) : root._wayY }
        }
        // Circle above home, from the side
        ShapePath {
            strokeColor:    root.lands ? "transparent" : root._wayColor
            strokeWidth:    2 * root._k
            fillColor:      "transparent"
            PathAngleArc { centerX: root._home; centerY: root._wayY; radiusX: 30 * root._k; radiusY: 7 * root._k; startAngle: 0; sweepAngle: 360 }
        }
    }
    Rectangle {
        x:      root._start - width / 2
        y:      (root._keeps ? root._wayY : root._ground - (root._ground - root._wayY) * 0.45) - height / 2
        width:  Math.round(11 * root._k)
        height: width
        radius: width / 2
        color:  Theme.textPrimary
    }
    Label {
        id:             wayLabel
        readonly property real _wayX:       root._start + Math.round(8 * root._k)
        /// Under the way only when it ends before the descent
        readonly property bool _aboveFence: root._textBelow && _wayX + width > root._home - Math.round(9 * root._k)
        x:              _aboveFence ? root._home - root._wall : _wayX
        y: {
            const gap = Math.round((root.lands ? 5 : 9) * root._k)
            return !root._textBelow ? root._wayY - height - gap
                    : !_aboveFence ? root._wayY + gap : root._y(root.ceiling) - height - Math.round(3 * root._k)
        }
        text:           root.returnText
        color:          root._wayColor
        font.weight:    Font.DemiBold
    }
    Label {
        id:         homeLabel
        x:          root._narrow ? 0 : root._home + Math.round(12 * root._k)
        // Under the ceiling of the fence, when the way is above it, and never on the ground
        y:          root._narrow ? root._ground + Math.round(32 * root._k)
                                 : Math.min((root._overFence ? root._y(root.ceiling) : root._wayY) + Math.round(10 * root._k), root._ground - height - Math.round(4 * root._k))
        width:      root._narrow ? root.width : root._wall - Math.round(18 * root._k)
        wrapMode:   Text.WordWrap
        text:       root.homeText
        staged:     root.homeStaged
    }
    Label {
        x:              root._home - width / 2
        y:              root._ground + Math.round(8 * root._k)
        text:           "H"
        color:          Theme.textPrimary
        font.weight:    Font.DemiBold
    }
}
