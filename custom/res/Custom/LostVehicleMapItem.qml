import QtQuick
import QtLocation

import QGroundControl
import QGroundControl.Controls

/// Last position of a vehicle whose connection closed while it was armed (LostVehicles). A tap opens the card again.
MapQuickItem {
    id: root

    /// LostVehicle, set by CustomMapItems
    property var customMapObject

    readonly property real _size: ScreenTools.defaultFontPixelHeight * 3

    visible:        !!customMapObject && customMapObject.coordinate.isValid
    anchorPoint.x:  _size / 2
    anchorPoint.y:  _size / 2
    z:              QGroundControl.zOrderVehicles

    // Not a binding: the object goes away before this item does
    Component.onCompleted: coordinate = customMapObject.coordinate

    sourceItem: Item {
        width:  root._size
        height: root._size

        Rectangle {
            anchors.fill:   parent
            radius:         width / 2
            color:          Theme.glassPill
            border.width:   2
            border.color:   Theme.warning
        }
        Image {
            anchors.centerIn:   parent
            width:              parent.width * 0.7
            sourceSize.width:   width
            fillMode:           Image.PreserveAspectFit
            source:             "/qmlimages/vehicleArrowOutline.svg"
            rotation:           root.customMapObject && !isNaN(root.customMapObject.heading) ? root.customMapObject.heading : 0
        }
        Rectangle {
            anchors.top:                parent.bottom
            anchors.topMargin:          Theme.spacingUnit / 2
            anchors.horizontalCenter:   parent.horizontalCenter
            width:                      label.implicitWidth + Theme.spacingUnit * 2
            height:                     label.implicitHeight + Theme.spacingUnit
            radius:                     height / 2
            color:                      Theme.toastFill
            border.width:               1
            border.color:               Theme.warning
            Text {
                id:                 label
                anchors.centerIn:   parent
                text:               root.customMapObject ? qsTr("Last position %1").arg(root.customMapObject.time) : ""
                color:              Theme.textPrimary
                font.family:        Theme.fontFamilyUi
                font.pixelSize:     Math.round(ScreenTools.defaultFontPixelHeight * 0.8)
                font.weight:        Font.Medium
            }
        }
        QGCMouseArea {
            anchors.fill:   parent
            onClicked:      QGroundControl.corePlugin.lostVehicles.show()
        }
    }
}
