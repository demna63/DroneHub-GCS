import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// The connection closed while a vehicle was armed (LostVehicles): where it was, over every view until the pilot answers.
Popup {
    id:             card
    parent:         Overlay.overlay
    x:              Math.round((parent.width - width) / 2)
    y:              Math.round(ScreenTools.toolbarHeight + 12 * _k) + globals.linkWarningHeight
    width:          Math.min(Math.round(520 * _k), parent.width - Math.round(24 * _k))
    height:         Math.min(implicitHeight, parent.height - y - Math.round(8 * _k))
    padding:        Math.round(18 * _k)
    modal:          false
    focus:          false
    closePolicy:    Popup.NoAutoClose
    visible:        lost.alert

    readonly property var   lost:   QGroundControl.corePlugin.lostVehicles
    readonly property real  _k:     ScreenTools.defaultFontPixelHeight / 16

    background: Rectangle {
        radius:         Theme.toastRadius
        color:          Theme.toastDangerFill
        border.width:   2
        border.color:   Theme.danger
    }

    component Line: Text {
        Layout.fillWidth:   true
        visible:            text !== ""
        textFormat:         Text.PlainText
        color:              Theme.textOnGlassStrong
        wrapMode:           Text.Wrap
        font.family:        Theme.fontFamilyUi
        font.pixelSize:     Math.round(14.5 * card._k)
    }

    contentItem: Flickable {
        implicitHeight: column.implicitHeight
        contentHeight:  column.implicitHeight
        interactive:    contentHeight > height
        clip:           interactive

        ColumnLayout {
            id:         column
            width:      parent.width
            spacing:    Math.round(10 * card._k)

            Line {
                text:               qsTr("The connection closed while the vehicle was armed")
                color:              Theme.textPrimary
                font.pixelSize:     Math.round(20 * card._k)
                font.weight:        Font.DemiBold
            }

            Repeater {
                model: card.lost.vehicles
                RowLayout {
                    id:                 place
                    required property var object
                    readonly property string _position: `${object.coordinate.latitude.toFixed(7)}, ${object.coordinate.longitude.toFixed(7)}`
                    Layout.fillWidth:   true
                    spacing:            Math.round(10 * card._k)
                    ColumnLayout {
                        Layout.fillWidth:   true
                        spacing:            Math.round(2 * card._k)
                        Line {
                            text:   card.lost.vehicles.count > 1 ? qsTr("Vehicle %1").arg(place.object.vehicleId) : ""
                            color:  Theme.textOnGlass
                        }
                        Line {
                            text:   place.object.altitude !== ""
                                        ? qsTr("Last position at %1, %2 above home").arg(place.object.time).arg(place.object.altitude)
                                        : qsTr("Last position at %1").arg(place.object.time)
                        }
                        Line {
                            text:           place._position
                            color:          Theme.textPrimary
                            font.family:    Theme.fontFamily
                        }
                    }
                    SettingButton {
                        text:       qsTr("Copy")
                        onClicked:  QGroundControl.copyToClipboard(place._position)
                    }
                }
            }

            Line {
                text:   qsTr("The place stays on the map until the vehicle reports a position again.")
                color:  Theme.textOnGlass
            }

            RowLayout {
                Layout.fillWidth:   true
                spacing:            Math.round(10 * card._k)
                Item { Layout.fillWidth: true }
                SettingButton {
                    text:       qsTr("Remove from the map")
                    onClicked:  card.lost.clear()
                }
                SettingButton {
                    text:       qsTr("Understood")
                    onClicked:  card.lost.acknowledge()
                }
            }
        }
    }
}
