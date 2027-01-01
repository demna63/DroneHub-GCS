import QtQuick

import QGroundControl

/// Teal edge over a list whose choice waits to be written; numbers and flags draw the same edge themselves.
Rectangle {
    anchors.fill:   parent
    radius:         parent && parent.background ? parent.background.radius : 0
    color:          "transparent"
    border.width:   1
    border.color:   Theme.telemetryAccent
}
