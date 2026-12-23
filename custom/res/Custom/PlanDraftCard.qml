import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// Mission drafted by Claude: what it is, and the choice to open it in Plan View or drop it.
/// Opening loads it there only; the upload stays the usual step in Plan View.
Popup {
    id:             card
    parent:         Overlay.overlay
    x:              Math.round((parent.width - width) / 2)
    y:              Math.round(ScreenTools.toolbarHeight + 28 * _k)
    width:          Math.min(Math.round(520 * _k), parent.width - Math.round(24 * _k))
    height:         Math.min(implicitHeight, parent.height - y - Math.round(8 * _k))
    padding:        Math.round(22 * _k)
    modal:          false
    focus:          true
    closePolicy:    Popup.CloseOnEscape | Popup.CloseOnPressOutside

    /// PlanMasterController of Plan View
    required property var planController
    signal loaded()

    readonly property var    draft:     QGroundControl.corePlugin.planDraft
    readonly property real   _k:        ScreenTools.defaultFontPixelHeight / 16
    property string          _problem:  ""

    onAboutToShow: {
        // As in the search: a slide that waits also listens to the space bar
        globals.guidedControllerFlyView.closeAll()
        _problem = ""
    }

    function _meters(value) {
        const units = QGroundControl.unitsConversion
        return `${units.metersToAppSettingsHorizontalDistanceUnits(value).toFixed(0)} ${units.appSettingsHorizontalDistanceUnitsString}`
    }

    function _finish() {
        switch (draft.finish) {
        case "return":  return qsTr("Return to launch")
        case "land":    return qsTr("Land at the last waypoint")
        default:        return qsTr("Hold at the last waypoint")
        }
    }

    background: Rectangle {
        radius:         Math.round(20 * card._k)
        color:          Theme.toastFill
        border.width:   1
        border.color:   Theme.fieldEdge
    }

    contentItem: Flickable {
        implicitHeight: column.implicitHeight
        contentHeight:  column.implicitHeight
        interactive:    contentHeight > height
        clip:           interactive

        ColumnLayout {
            id:         column
            width:      parent.width
            spacing:    Math.round(12 * card._k)

            Text {
                Layout.fillWidth:   true
                text:               qsTr("Mission drafted by Claude")
                color:              Theme.telemetryAccent
                font.family:        Theme.fontFamilyUi
                font.pixelSize:     Math.round(13.5 * card._k)
                font.weight:        Font.Medium
            }
            Text {
                Layout.fillWidth:   true
                text:               card.draft.title
                textFormat:         Text.PlainText
                color:              Theme.textPrimary
                wrapMode:           Text.Wrap
                font.family:        Theme.fontFamilyUi
                font.pixelSize:     Math.round(20 * card._k)
                font.weight:        Font.DemiBold
            }
            Text {
                Layout.fillWidth:   true
                visible:            text !== ""
                text:               card.draft.reason
                textFormat:         Text.PlainText
                color:              Theme.textOnGlass
                wrapMode:           Text.Wrap
                font.family:        Theme.fontFamilyUi
                font.pixelSize:     Math.round(14.5 * card._k)
            }

            Repeater {
                model: [
                    [qsTr("Waypoints"),             card.draft.waypointCount],
                    [qsTr("Whole route"),           card._meters(card.draft.distance)],
                    [qsTr("Farthest from home"),    card._meters(card.draft.farthest)],
                    [qsTr("Highest above home"),    card._meters(card.draft.highest)],
                    [qsTr("At the end"),            card._finish()]
                ]
                RowLayout {
                    id:                 factRow
                    required property var modelData
                    Layout.fillWidth:   true
                    spacing:            Math.round(12 * card._k)
                    Text {
                        Layout.fillWidth:   true
                        text:               factRow.modelData[0]
                        color:              Theme.textOnGlass
                        elide:              Text.ElideRight
                        font.family:        Theme.fontFamilyUi
                        font.pixelSize:     Math.round(14.5 * card._k)
                    }
                    Text {
                        text:               factRow.modelData[1]
                        color:              Theme.textPrimary
                        font.family:        Theme.fontFamilyUi
                        font.pixelSize:     Math.round(14.5 * card._k)
                        font.weight:        Font.Medium
                    }
                }
            }

            Text {
                Layout.fillWidth:   true
                text:               qsTr("Terrain, buildings and trees were not checked. Look at the route and the heights in Plan View before you upload it.")
                color:              Theme.warning
                wrapMode:           Text.WordWrap
                font.family:        Theme.fontFamilyUi
                font.pixelSize:     Math.round(13.5 * card._k)
            }
            Text {
                Layout.fillWidth:   true
                visible:            card.planController.dirtyForSave && card.planController.containsItems
                text:               qsTr("The plan open now has changes that are not saved. The draft replaces its mission; the geofence and rally points stay.")
                color:              Theme.warning
                wrapMode:           Text.WordWrap
                font.family:        Theme.fontFamilyUi
                font.pixelSize:     Math.round(13.5 * card._k)
            }
            Text {
                Layout.fillWidth:   true
                visible:            card._problem !== ""
                text:               card._problem
                textFormat:         Text.PlainText
                color:              Theme.warning
                wrapMode:           Text.Wrap
                font.family:        Theme.fontFamilyUi
                font.pixelSize:     Math.round(14.5 * card._k)
            }

            RowLayout {
                Layout.fillWidth:   true
                Layout.topMargin:   Math.round(4 * card._k)
                spacing:            Math.round(10 * card._k)
                Item { Layout.fillWidth: true }
                SettingButton {
                    text:       qsTr("Discard")
                    onClicked: {
                        card.draft.discard()
                        card.close()
                    }
                }
                SettingButton {
                    text:       qsTr("Open in Plan View")
                    enabled:    card.draft.available
                    onClicked: {
                        card._problem = card.draft.open(card.planController)
                        if (card._problem === "") {
                            card.close()
                            card.loaded()
                        }
                    }
                }
            }
        }
    }
}
