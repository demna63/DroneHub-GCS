import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// What the vehicle does when something fails, one line for each case: what happens on the left, the action on the right.
/// A line without protection is amber. A click asks for the rows where the case is set up.
Rectangle {
    id: board

    /// [{ id, event, when, action, except, warning, staged }]: `when` is the condition, `except` where the action does not come
    property var rows: []
    signal chosen(string id)

    readonly property real _k:      ScreenTools.defaultFontPixelHeight / 16
    readonly property bool _stacked: width < 430 * _k

    implicitHeight: list.implicitHeight + Math.round(12 * _k)
    radius:         Math.round(Theme.radiusCard * _k)
    color:          Theme.cardFill
    border.width:   1
    border.color:   Theme.glassPanelEdge

    component Line: Text {
        Layout.fillWidth:       true
        Layout.preferredWidth:  1
        visible:                text !== ""
        wrapMode:               Text.WordWrap
        font.family:            Theme.fontFamilyUi
        font.pixelSize:         Math.round(13 * board._k)
        color:                  Theme.textOnGlassQuiet
    }

    Column {
        id:     list
        y:      Math.round(6 * board._k)
        width:  parent.width

        Repeater {
            model: board.rows.length

            AbstractButton {
                id: row
                required property int index
                // The list is made anew with every change; the buttons stay, and so does the focus
                readonly property var entry: board.rows[index] || ({})

                objectName:         "failsafe_" + entry.id
                width:              list.width
                implicitHeight:     cells.implicitHeight + Math.round(18 * board._k)
                hoverEnabled:       !ScreenTools.isMobile
                focusPolicy:        Qt.TabFocus
                Accessible.name:    [entry.event, entry.when, entry.action, entry.except].filter(text => !!text).join(", ")
                onClicked:          board.chosen(entry.id)

                background: Item {
                    Rectangle {
                        anchors.fill:           parent
                        anchors.leftMargin:     Math.round(6 * board._k)
                        anchors.rightMargin:    anchors.leftMargin
                        radius:                 Math.round(Theme.radiusSegment * board._k)
                        color:                  row.hovered || row.down ? Theme.segmentHover : "transparent"
                        FocusRing { shown: row.visualFocus }
                    }
                    Rectangle {
                        x:          Math.round(16 * board._k)
                        width:      parent.width - x * 2
                        height:     1
                        visible:    row.index > 0
                        color:      Theme.rowDivider
                    }
                }
                contentItem: Item {
                    GridLayout {
                        id:             cells
                        x:              Math.round(16 * board._k)
                        y:              Math.round(9 * board._k)
                        width:          parent.width - x * 2
                        columns:        board._stacked ? 1 : 2
                        columnSpacing:  Math.round(16 * board._k)
                        rowSpacing:     Math.round(5 * board._k)

                        ColumnLayout {
                            Layout.fillWidth:       true
                            Layout.preferredWidth:  11
                            Layout.alignment:       Qt.AlignTop
                            spacing:                Math.round(1 * board._k)
                            Line {
                                text:           row.entry.event || ""
                                color:          Theme.textPrimary
                                font.pixelSize: Math.round(15 * board._k)
                                font.weight:    Font.Medium
                            }
                            Line { text: row.entry.when || "" }
                        }
                        RowLayout {
                            Layout.fillWidth:       true
                            Layout.preferredWidth:  9
                            Layout.alignment:       Qt.AlignTop
                            spacing:                Math.round(9 * board._k)
                            Dart {
                                Layout.alignment:   Qt.AlignTop
                                Layout.topMargin:   Math.round(4 * board._k)
                                implicitHeight:     Math.round(11 * board._k)
                                color:              actionText.color
                            }
                            ColumnLayout {
                                Layout.fillWidth:   true
                                spacing:            Math.round(1 * board._k)
                                Line {
                                    id:             actionText
                                    text:           row.entry.action || ""
                                    color:          row.entry.warning ? Theme.warning : row.entry.staged ? Theme.telemetryAccent : Theme.textPrimary
                                    font.pixelSize: Math.round(15 * board._k)
                                    font.weight:    Font.DemiBold
                                }
                                Line { text: row.entry.except || "" }
                            }
                        }
                    }
                }
            }
        }
    }
}
