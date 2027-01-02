import QtQuick

/// Where the keyboard is: a white ring, outside the control it is put in. The edge of the control itself
/// says something else (teal: waits to be written, amber: refused), and both can be true at once.
Rectangle {
    property bool   shown:          false
    /// Free space between the control and the ring; below 0 the ring is inside, where there is no room around
    property real   gap:            2
    property real   controlRadius:  parent && parent.radius !== undefined ? parent.radius : 0
    readonly property real _out:    gap < 0 ? 0 : gap + border.width

    anchors.fill:       parent
    anchors.margins:    -_out
    z:                  1
    visible:            shown
    color:              "transparent"
    radius:             controlRadius + _out
    border.width:       2
    border.color:       Theme.textPrimary
}
