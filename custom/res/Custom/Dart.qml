import QtQuick
import QtQuick.Shapes

/// The dart: marks the line of a list that is true right now. White, as everything measured.
Item {
    id:             dart
    implicitWidth:  height
    implicitHeight: 13

    property color color: Theme.textPrimary

    Shape {
        anchors.fill:           parent
        preferredRendererType:  Shape.CurveRenderer
        ShapePath {
            strokeColor:    "transparent"
            fillColor:      dart.color
            PathSvg {
                path: {
                    const u = dart.height
                    return `M0 0L${u} ${u / 2}L0 ${u}L${u * 0.28} ${u / 2}Z`
                }
            }
        }
    }
}
