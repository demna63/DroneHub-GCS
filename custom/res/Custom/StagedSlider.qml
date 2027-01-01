import QtQuick

import QGroundControl
import QGroundControl.Controls

/// Horizontal slider of a staged parameter: white while it stands where the vehicle has it, teal once moved.
QGCSlider {
    id: slider

    property bool staged: false

    background: Rectangle {
        y:              Math.round((slider.height - height) / 2)
        width:          slider.width
        height:         slider._barHeight
        implicitWidth:  slider._implicitBarLength
        implicitHeight: slider._barHeight
        radius:         height / 2
        color:          Theme.meterTrack

        Rectangle {
            objectName: "sliderFill"
            visible:    slider.enabled
            x:          slider.mirrored ? parent.width - width : 0
            width:      parent.width * slider.position
            height:     parent.height
            radius:     parent.radius
            color:      slider.staged ? Theme.telemetryAccent : Theme.scaleFill
        }
    }
}
