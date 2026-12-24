import QtQuick
import QtQuick.Layouts

/// A changing number that does not move its neighbours: every digit takes the same width, and the cell
/// is as wide as the widest text it is meant for. Set font.pixelSize or font.pointSize.
Text {
    id: root

    /// The widest usual text, for example "100%". A longer text makes the cell wider.
    property string widest

    readonly property real cellWidth: Math.ceil(Math.max(implicitWidth, metrics.advanceWidth))

    color:                  Theme.textPrimary
    font.family:            Theme.fontFamilyNumeric
    width:                  cellWidth
    Layout.minimumWidth:    cellWidth
    horizontalAlignment:    Text.AlignHCenter
    font.features:          { "tnum": 1, "kern": 0 }

    TextMetrics {
        id:     metrics
        font:   root.font
        text:   root.widest
    }
}
