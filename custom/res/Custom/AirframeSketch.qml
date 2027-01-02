import QtQuick
import QtQuick.Shapes

import QGroundControl
import QGroundControl.Controls

/// Plan view of a PX4 airframe group, nose up, drawn with the line of FrameSketch. Only the shape: motor numbers
/// and directions are on the motors page. A group that the app does not know keeps the image of QGroundControl.
Item {
    id: root

    /// Name of the group in the airframe list of PX4
    property string airframe
    /// Image of QGroundControl
    property url    fallback
    readonly property bool known: _multirotor !== undefined || _shape !== undefined

    readonly property var _multirotor:  _multirotors[airframe]
    readonly property var _shape:       _shapes[airframe]
    readonly property string _plane:    "M100 14C108 22 110 34 110 50V74L186 92V106L110 108L106 160L136 174V184L100 180L64 184V174L94 160L90 108L14 106V92L90 74V50C90 34 92 22 100 14Z"

    /// FRAME_CLASS and FRAME_TYPE of FrameSketch
    readonly property var _multirotors: ({
        "Quadrotor x": [1, 1], "Quadrotor +": [1, 0],
        "Hexarotor x": [2, 1], "Hexarotor +": [2, 0], "Hexarotor Coaxial": [5, -1],
        "Octorotor x": [3, 1], "Octorotor +": [3, 0], "Octorotor Coaxial": [4, 1],
        "Dodecarotor cox": [12, 1], "Tricopter Y+": [7, -1]
    })
    /// On a field of 200 x 200: body, what has no body (booms, wheels, a propeller from the side), rotors as x, y, radius
    readonly property var _shapes: ({
        "Quadrotor H":      { body: "", lines: "M44 48H156M44 152H156M100 48V152", rotors: [[44, 48, 32], [156, 48, 32], [44, 152, 32], [156, 152, 32]] },
        "Standard Plane":   { body: _plane, lines: "M78 14H122", rotors: [] },
        "Plane A-Tail":     { body: "M100 28C110 40 110 56 110 72L188 84V98L110 104L106 126H94L90 104L12 98V84L90 72C90 56 90 40 100 28Z",
                              lines: "M62 101V164M138 101V164M62 164L100 148L138 164V174L100 158L62 174Z", rotors: [] },
        "Flying Wing":      { body: "M100 46L190 112V130L128 118L100 126L72 118L10 130V112Z", lines: "M80 134H120M100 126V134", rotors: [] },
        "Standard VTOL":    { body: _plane, lines: "M50 46V150M150 46V150", rotors: [[50, 46, 24], [150, 46, 24], [50, 150, 24], [150, 150, 24]] },
        "VTOL Tiltrotor":   { body: "M100 24C110 34 112 50 112 66L172 96V112L110 112L104 138H96L90 112L28 112V96L88 66C88 50 90 34 100 24Z",
                              lines: "M44 54V102M156 54V102M100 138V166", rotors: [[44, 54, 27], [156, 54, 27], [100, 166, 24]] },
        "VTOL Tailsitter":  { body: "M100 40C108 50 110 64 110 78H178V118L110 128L104 150H96L90 128L22 118V78H90C90 64 92 50 100 40Z",
                              lines: "M30 62H78M122 62H170M54 62V78M146 62V78", rotors: [] },
        "Helicopter":       { body: "M100 28C122 34 124 62 120 86L106 114L104 170H96L94 114L80 86C76 62 78 34 100 28Z", lines: "M112 148V188M104 168H112", rotors: [[100, 78, 64]] },
        "Autogyro":         { body: "M100 26C118 34 120 62 116 86L105 114L104 164H130V178H70V164H96L95 114L84 86C80 62 82 34 100 26Z", lines: "M78 20H122", rotors: [[100, 82, 58]] },
        "Airship":          { body: "M100 10C144 40 144 124 114 178H86C56 124 56 40 100 10Z", lines: "M72 150L46 172V188L86 178M128 150L154 172V188L114 178M56 92H66M134 92H144", rotors: [[42, 92, 14], [158, 92, 14]] },
        "Balloon":          { body: "M86 158H114V182H86Z", lines: "M70 122L90 158M130 122L110 158", rotors: [[100, 74, 58]] },
        "Rover":            { body: "M72 22H128Q138 22 138 32V168Q138 178 128 178H72Q62 178 62 168V32Q62 22 72 22Z", lines: "M76 76L82 58H118L124 76ZM44 38H58V76H44ZM142 38H156V76H142ZM44 124H58V162H44ZM142 124H156V162H142Z", rotors: [] },
        "Free-Flyer":       { body: "M52 52H148V148H52Z", lines: "M70 48L60 28H80ZM130 48L120 28H140ZM70 152L60 172H80ZM130 152L120 172H140ZM48 70L28 60V80ZM48 130L28 120V140ZM152 70L172 60V80ZM152 130L172 120V140Z", rotors: [] },
        "Underwater Robot": { body: "M100 14C120 28 120 60 120 90V142L108 176H92L80 142V90C80 60 80 28 100 14Z", lines: "M80 136L58 158V172L90 168M120 136L142 158V172L110 168M84 184H116M100 176V184", rotors: [] },
        "Vectored 6 DOF UUV": { body: "M64 30H136V170H64Z", lines: "M74 58L90 42M126 58L110 42M74 142L90 158M126 142L110 158M58 78H64M58 122H64M136 78H142M136 122H142", rotors: [[42, 78, 16], [42, 122, 16], [158, 78, 16], [158, 122, 16]] },
        "Simulation":       { body: "M34 42H166V132H34Z", lines: "M88 132L82 160H118L112 132M66 160H134M62 110L84 84L104 98L138 62", rotors: [] }
    })

    FrameSketch {
        anchors.fill:   parent
        visible:        root._multirotor !== undefined
        frameClass:     root._multirotor ? root._multirotor[0] : 0
        frameType:      root._multirotor ? root._multirotor[1] : -1
    }

    Item {
        anchors.centerIn:   parent
        width:              200
        height:             200
        scale:              Math.min(root.width, root.height) / 200
        visible:            root._shape !== undefined

        Repeater {
            model: root._shape ? root._shape.rotors : []
            Rectangle {
                required property var modelData
                x:              modelData[0] - radius
                y:              modelData[1] - radius
                width:          radius * 2
                height:         width
                radius:         modelData[2]
                color:          Theme.frameDisc
                border.width:   2.5
                border.color:   Theme.frameLine
            }
        }
        Shape {
            anchors.fill:           parent
            preferredRendererType:  Shape.CurveRenderer
            ShapePath {
                strokeColor:    Theme.frameLine
                strokeWidth:    2.5
                joinStyle:      ShapePath.RoundJoin
                fillColor:      Theme.frameDisc
                PathSvg { path: root._shape ? root._shape.body : "" }
            }
            ShapePath {
                strokeColor:    Theme.frameLine
                strokeWidth:    2.5
                joinStyle:      ShapePath.RoundJoin
                capStyle:       ShapePath.RoundCap
                fillColor:      "transparent"
                PathSvg { path: root._shape ? root._shape.lines : "" }
            }
        }
    }

    // The nose, as on the other multirotors
    Dart {
        visible:            root.airframe === "Quadrotor H"
        anchors.centerIn:   parent
        height:             Math.round(30 * Math.min(root.width, root.height) / 200)
        rotation:           -90
    }

    Image {
        anchors.fill:       parent
        visible:            !root.known
        source:             root.known ? "" : root.fallback
        sourceSize.width:   width
        fillMode:           Image.PreserveAspectFit
    }
}
