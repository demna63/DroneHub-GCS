import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window

import QGroundControl
import QGroundControl.Controls

/// What waits to be written to the vehicle, old value and new, with "Write to vehicle". The list is the
/// confirmation: the write happens only from this button and each parameter is confirmed by the vehicle.
Rectangle {
    id: root

    /// PID tuning pages: controller gains can be written in flight too, by holding the button
    property bool allowInFlight:    false
    readonly property var  _vehicle: QGroundControl.multiVehicleManager.activeVehicle
    readonly property bool _armed:   _vehicle ? _vehicle.armed : false
    /// The button must be held: a touch by mistake must not change a flying vehicle
    readonly property bool _hold:    allowInFlight && _armed

    readonly property var  stage:   QGroundControl.corePlugin.stagedParameters
    readonly property real _k:      ScreenTools.defaultFontPixelHeight / 16
    function _plain(value) {
        return String(value).replace(/&/g, "&amp;").replace(/</g, "&lt;")
    }

    readonly property bool _narrow: width < 620 * _k

    visible:        stage.count > 0 || stage.message !== ""

    Component.onCompleted: {
        Theme.stagedBars++
        _reportHeight()
    }
    Component.onDestruction: {
        Theme.stagedBars--
        if (allowInFlight) {
            Theme.stagedBarHeight = 0
        }
    }
    onHeightChanged:            _reportHeight()
    onVisibleChanged:           _reportHeight()
    /// Only the tuning pages ask for it: their chart fills the page
    function _reportHeight() {
        if (allowInFlight) {
            Theme.stagedBarHeight = visible ? height + ScreenTools.defaultFontPixelHeight : 0
        }
    }

    implicitHeight: layout.implicitHeight + layout.y * 2
    radius:         Math.round(Theme.radiusStagedBar * _k)
    color:          Theme.stagedBarFill
    border.width:   1
    border.color:   stage.failed ? Theme.warning : Theme.glassEdge

    // Good news goes away by itself; a failure and a needed restart stay until they are closed
    Timer {
        interval:       4000
        running:        root.visible && root.stage.count === 0 && root.stage.message !== "" && !root.stage.failed && !root.stage.rebootRequired
        onTriggered:    root.stage.discardAll()
    }

    // Clicks must not reach the page below
    MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons; onWheel: (wheel) => wheel.accepted = true }

    GridLayout {
        id:             layout
        x:              Math.round((root._narrow ? 12 : 18) * root._k)
        y:              Math.round((root._narrow ? 9 : 13) * root._k)
        width:          parent.width - x * 2
        columns:        root._narrow ? 1 : 2
        columnSpacing:  Math.round(18 * root._k)
        rowSpacing:     Math.round(10 * root._k)

        ColumnLayout {
            Layout.fillWidth:       true
            Layout.preferredWidth:  1   // the texts wrap; they must not widen the bar
            spacing:                Math.round(7 * root._k)

            Text {
                Layout.fillWidth:   true
                // Phones: the list of changes says it
                visible:            !root._narrow || root.stage.writing || root.stage.message !== ""
                text:               root.stage.writing ? qsTr("Writing, changes left: %1").arg(root.stage.count)
                                    : root.stage.message !== "" ? root.stage.message
                                    : qsTr("Changes not in the vehicle yet: %1").arg(root.stage.count)
                color:              root.stage.failed ? Theme.warning : Theme.textPrimary
                wrapMode:           Text.WordWrap
                font.family:        Theme.fontFamilyUi
                font.pixelSize:     Math.round(15 * root._k)
                font.weight:        Font.DemiBold
            }
            Text {
                Layout.fillWidth:   true
                visible:            root.stage.suggestionReason !== ""
                text:               qsTr("Claude suggests: %1").arg(root.stage.suggestionReason)
                textFormat:         Text.PlainText
                color:              Theme.textOnGlass
                wrapMode:           Text.WordWrap
                maximumLineCount:   root._narrow ? 3 : 6
                elide:              Text.ElideRight
                font.family:        Theme.fontFamilyUi
                font.pixelSize:     Math.round(13.5 * root._k)
            }
            Text {
                Layout.fillWidth:   true
                visible:            root._hold && root.stage.count > 0 && !root.stage.writing && text !== root.stage.message
                text:               root.stage.flightObstacle !== "" ? root.stage.flightObstacle
                                    : qsTr("The vehicle is armed: hold the button for a second to write these gains now")
                color:              Theme.warning
                wrapMode:           Text.WordWrap
                font.family:        Theme.fontFamilyUi
                font.pixelSize:     Math.round(13.5 * root._k)
            }
            Flickable {
                id:                     changeList
                Layout.fillWidth:       true
                Layout.preferredHeight: root._narrow ? Math.round(30 * root._k) : Math.min(chips.height, Math.round(142 * root._k))
                visible:                root.stage.count > 0
                contentHeight:          chips.height
                contentWidth:           chips.width
                interactive:            contentHeight > height || contentWidth > width
                clip:                   true

                Flow {
                    id:         chips
                    // One row that scrolls sideways on phones
                    width:      root._narrow ? 100000 : changeList.width
                    onChildrenRectChanged: if (root._narrow) { changeList.contentWidth = childrenRect.width }
                    spacing:    Math.round(7 * root._k)
                    Repeater {
                        model: root.stage.changes
                        Rectangle {
                            required property var modelData
                            width:          Math.min(chips.width, chipText.implicitWidth + Math.round(22 * root._k))
                            height:         Math.max(Math.round(30 * root._k), chipText.contentHeight + Math.round(13 * root._k))
                            radius:         Math.round(9 * root._k)
                            color:          Theme.fieldFill
                            border.width:   modelData.error !== "" || modelData.suggested ? 1 : 0
                            border.color:   modelData.error !== "" ? Theme.warning : Theme.telemetryAccent
                            Text {
                                id:                     chipText
                                anchors.centerIn:       parent
                                width:                  Math.min(implicitWidth, parent.width - Math.round(22 * root._k))
                                // Never cut short: this is what the user agrees to
                                wrapMode:               Text.Wrap
                                textFormat:             Text.StyledText
                                text:                   `${modelData.suggested ? "Claude · " : ""}${modelData.name}&nbsp; ${root._plain(modelData.from)} → <font color="${Theme.telemetryAccent}">${root._plain(modelData.to)}</font>`
                                color:                  Theme.textOnGlassStrong
                                font.family:            Theme.fontFamilyUi
                                font.pixelSize:         Math.round(13.5 * root._k)
                            }
                        }
                    }
                }
            }
            Text {
                Layout.fillWidth:   true
                visible:            root.stage.rebootRequired && !root.stage.writing && !root._narrow
                text:               root.stage.count > 0 ? qsTr("Restart the autopilot after writing: some of these work only after that")
                                    : qsTr("Restart the autopilot: some of the new values work only after that")
                color:              Theme.textOnGlass
                wrapMode:           Text.WordWrap
                font.family:        Theme.fontFamilyUi
                font.pixelSize:     Math.round(13 * root._k)
            }
        }

        RowLayout {
            Layout.alignment:       Qt.AlignRight | Qt.AlignVCenter
            Layout.fillWidth:       root._narrow
            Layout.preferredWidth:  root._narrow ? 1 : -1
            spacing:                Math.round((root._narrow ? 7 : 10) * root._k)

            SettingButton {
                Layout.preferredWidth: root._narrow ? contentItem.implicitWidth + Math.round(18 * root._k) : -1
                text:       root.stage.count > 0 ? qsTr("Cancel") : qsTr("Close")
                enabled:    !root.stage.writing
                onClicked:  root.stage.discardAll()
            }
            AbstractButton {
                id:             writeButton
                Layout.fillWidth:       root._narrow
                Layout.preferredWidth:  root._narrow ? 1 : -1
                visible:        root.stage.count > 0
                enabled:        root.stage.canWrite && (!root._hold || root.stage.flightObstacle === "")
                hoverEnabled:   !ScreenTools.isMobile
                focusPolicy:    Qt.TabFocus
                implicitHeight: Math.round(Theme.writeHeight * root._k)
                implicitWidth:  writeText.implicitWidth + Math.round(44 * root._k)
                opacity:        enabled ? 1 : 0.45
                text:           root._hold ? qsTr("Hold to write") : root.stage.failed ? qsTr("Try again") : qsTr("Write to vehicle")

                property real held: 0   ///< 0..1 of the hold
                NumberAnimation on held {
                    id:         holding
                    running:    root._hold && writeButton.pressed
                    from:       0
                    to:         1
                    duration:   1000
                    onRunningChanged: if (!running && writeButton.held < 1) { writeButton.held = 0 }
                    onFinished: {
                        writeButton.held = 0
                        if (root._hold && !writeButton.typedNumberTaken()) {
                            root.stage.writeInFlight()
                        }
                    }
                }
                /// A number still being typed belongs to this write, or stops it when it is not valid.
                /// True when there was one: the completed list is shown first.
                function typedNumberTaken() {
                    const item = root.Window.activeFocusItem
                    if (item && typeof item.commit === "function" && item._edited) {
                        item.commit()
                        return true
                    }
                    return false
                }
                onClicked: {
                    if (!root._hold && !typedNumberTaken()) {
                        root.stage.write()
                    }
                }
                background: Rectangle {
                    radius:         Math.round(Theme.radiusPrimary * root._k)
                    color:          writeButton.pressed ? Qt.darker(Theme.brandPrimary, 1.2) : writeButton.hovered ? Qt.lighter(Theme.brandPrimary, 1.08) : Theme.brandPrimary
                    border.width:   writeButton.visualFocus ? 2 : 0
                    border.color:   Theme.telemetryAccent
                    clip:           true
                    Rectangle {
                        width:      parent.width * writeButton.held
                        height:     parent.height
                        radius:     parent.radius
                        visible:    writeButton.held > 0
                        color:      Theme.holdFill
                    }
                }
                contentItem: Text {
                    id:                     writeText
                    text:                   writeButton.text
                    elide:                  Text.ElideRight
                    color:                  Theme.textPrimary
                    horizontalAlignment:    Text.AlignHCenter
                    verticalAlignment:      Text.AlignVCenter
                    font.family:            Theme.fontFamilyUi
                    font.pixelSize:         Math.round(15 * root._k)
                    font.weight:            Font.DemiBold
                }
            }
        }
    }
}
