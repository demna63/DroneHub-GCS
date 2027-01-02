import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls
import QGroundControl.AutoPilotPlugins.PX4

import Custom

/// PX4 airframe page: the groups as drawings, below them what the vehicle has and what was chosen. Nothing goes to
/// the vehicle before "Apply and Restart" and its confirmation: PX4 resets its parameters with a new airframe.
SetupPage {
    id:             airframePage
    pageComponent:  _custom ? customFrame : airframeList
    // A very narrow page needs the room for the list. Not while disabled: the reason stands beside the description
    pageDescription: _tight && enabled || !vehicleComponent ? "" : vehicleComponent.description

    /// Theme.inSettingsPage(): controls take the size of the settings pages
    readonly property bool flatSettingsGroups:  true
    readonly property bool _custom:             controller.showCustomConfigPanel
    readonly property real _k:                  ScreenTools.defaultFontPixelHeight / 16
    readonly property real _pageWidth:          Math.min(availableWidth - ScreenTools.defaultFontPixelWidth, ScreenTools.defaultFontPixelHeight * 58)

    readonly property bool _isSet:              controller.currentAirframeType !== ""
    /// Something was chosen on this page, also when it is what the vehicle has
    property bool   _picked:                    false
    property string _type:                      controller.currentAirframeType
    property string _model:                     controller.currentVehicleName
    property int    _currentId:                 0
    readonly property bool _differs:            controller.autostartId !== _currentId

    readonly property string _warning:          qsTr("Applying resets all parameters except the radio calibration and restarts the vehicle.")
    /// On a very narrow page the whole warning stands over the list and the bar, which is always seen, has a short one:
    /// the whole one would cover the page
    readonly property bool _tight:              width < 320 * _k

    Component.onCompleted: _currentId = controller.autostartId

    function _pick(type, index) {
        _type = type.name
        _model = type.airframes[index].text
        _picked = true
        controller.autostartId = type.airframes[index].autostartId
    }

    AirframeComponentController { id: controller }

    Component {
        id: customFrame

        Item {
            width:  availableWidth
            height: customColumn.implicitHeight + Math.round(20 * airframePage._k)

            ColumnLayout {
                id:         customColumn
                y:          Math.round(10 * airframePage._k)
                width:      Math.min(airframePage._pageWidth, Math.round(620 * airframePage._k))
                spacing:    Math.round(4 * airframePage._k)

                ParamNote { warning: true; text: qsTr("Your vehicle is using a custom airframe configuration. ").trim() }
                ParamNote { text: qsTr("This configuration can only be modified through the Parameter Editor.\n\n").trim() }
                ParamNote { text: qsTr("If you want to reset your airframe configuration and select a standard configuration, click 'Reset' below.") }
                SettingButton {
                    objectName:         "airframeSetup_resetButton"
                    Layout.topMargin:   Math.round(8 * airframePage._k)
                    text:               qsTr("Reset")
                    enabled:            sys_autostart !== null
                    property var sys_autostart: controller.getParameterFact(-1, "SYS_AUTOSTART")
                    onClicked: {
                        if (sys_autostart) {
                            sys_autostart.value = 0
                        }
                    }
                }
            }
        }
    }

    Component {
        id: airframeList

        Item {
            id:     listPage
            width:  availableWidth
            height: content.implicitHeight + applyBar.height + ScreenTools.defaultFontPixelHeight * 3

            /// The groups under their headings; the order inside is QGroundControl's, common ones first
            readonly property var _sections: {
                const sections = [
                    { heading: qsTr("Multirotors"),     types: [], has: name => /rotor|^Tricopter/.test(name) && !name.startsWith("VTOL") },
                    { heading: qsTr("Planes"),          types: [], has: name => /Plane|Wing/.test(name) },
                    { heading: "VTOL",                  types: [], has: name => name.includes("VTOL") },
                    { heading: qsTr("Other vehicles"),  types: [], has: name => true }
                ]
                const types = Array.from(controller.airframeTypes)
                types.forEach((type, i) => sections.find(section => section.has(type.name)).types.push({ type: type, index: i }))
                return sections.filter(section => section.types.length > 0)
            }

            ColumnLayout {
                id:         content
                width:      airframePage._pageWidth
                spacing:    0

                readonly property real gap:         Math.round(10 * airframePage._k)
                readonly property int  columns:     Math.max(width < 250 * airframePage._k ? 1 : 2, Math.floor((width + gap) / (Math.round(158 * airframePage._k) + gap)))
                readonly property real tileWidth:   Math.floor((width - gap * (columns - 1)) / columns)

                ParamNote {
                    objectName: "airframeSetup_warningOnTop"
                    visible:    airframePage._tight
                    warning:    true
                    text:       airframePage._warning
                }
                Repeater {
                    model: listPage._sections

                    ParamSection {
                        id:                 section
                        required property var modelData
                        Layout.fillWidth:   true
                        heading:            modelData.heading

                        Flow {
                            Layout.fillWidth:   true
                            Layout.topMargin:   Math.round(6 * airframePage._k)
                            spacing:            content.gap

                            Repeater {
                                model: section.modelData.types
                                AirframeTile { width: content.tileWidth }
                            }
                        }
                    }
                }
            }
        }
    }

    component AirframeTile: AbstractButton {
        id: tile

        required property var   modelData
        readonly property var   type:                   modelData.type
        readonly property bool  several:                type.airframes.length > 1
        readonly property bool  inVehicle:              type.name === controller.currentAirframeType
        // For tests
        readonly property string airframeTypeName:      type.name
        readonly property bool  airframeTypeSelected:   type.name === airframePage._type
        readonly property bool  _waits:                 airframeTypeSelected && airframePage._differs

        objectName:         "airframeTypeBox_" + modelData.index
        height:             Math.round(188 * airframePage._k)
        hoverEnabled:       !ScreenTools.isMobile
        focusPolicy:        Qt.TabFocus
        onClicked:          airframePage._pick(type, several ? models.currentIndex : 0)
        Accessible.role:    Accessible.RadioButton
        Accessible.name:    type.name
        Accessible.checked: airframeTypeSelected

        background: Rectangle {
            radius:         Math.round(Theme.radiusCard * airframePage._k)
            color:          tile.airframeTypeSelected ? Theme.selectedFill : tile.pressed ? Theme.fieldHover : tile.hovered ? Theme.navSelectedFill : Theme.cardFill
            border.width:   1
            border.color:   tile._waits ? Theme.telemetryAccent : tile.airframeTypeSelected ? Theme.textPrimary : Theme.fieldEdge
            Behavior on color { ColorAnimation { duration: Theme.motionHover } }
            FocusRing { shown: tile.visualFocus }
        }
        contentItem: Item {
            AirframeSketch {
                id:                         sketch
                y:                          Math.round(12 * airframePage._k)
                anchors.horizontalCenter:   parent.horizontalCenter
                width:                      Math.round(88 * airframePage._k)
                height:                     width
                airframe:                   tile.type.name
                fallback:                   tile.type.imageResource
            }
            Text {
                anchors.top:            sketch.bottom
                anchors.topMargin:      Math.round(8 * airframePage._k)
                width:                  parent.width
                horizontalAlignment:    Text.AlignHCenter
                text:                   tile.type.name
                color:                  Theme.textPrimary
                elide:                  Text.ElideRight
                fontSizeMode:           Text.HorizontalFit
                minimumPixelSize:       Math.round(12 * airframePage._k)
                font.family:            Theme.fontFamilyUi
                font.pixelSize:         Math.round(15 * airframePage._k)
                font.weight:            tile.airframeTypeSelected ? Font.DemiBold : Font.Medium
            }
            QGCComboBox {
                id:                     models
                objectName:             tile.type.name + "ComboBox"
                visible:                tile.several
                anchors.bottom:         parent.bottom
                anchors.bottomMargin:   Math.round(8 * airframePage._k)
                anchors.left:           parent.left
                anchors.right:          parent.right
                anchors.margins:        Math.round(8 * airframePage._k)
                model:                  tile.type.airframes
                textRole:               "text"
                Accessible.name:        tile.type.name
                Component.onCompleted: {
                    if (tile.inVehicle) {
                        currentIndex = controller.currentVehicleIndex
                    }
                }
                onActivated:            (index) => airframePage._pick(tile.type, index)
            }
            Text {
                visible:                !tile.several
                anchors.bottom:         parent.bottom
                anchors.bottomMargin:   Math.round(8 * airframePage._k)
                anchors.left:           parent.left
                anchors.right:          parent.right
                anchors.margins:        Math.round(8 * airframePage._k)
                height:                 models.height
                horizontalAlignment:    Text.AlignHCenter
                verticalAlignment:      Text.AlignVCenter
                text:                   tile.type.airframes.length > 0 ? tile.type.airframes[0].text : ""
                color:                  Theme.textOnGlass
                wrapMode:               Text.WordWrap
                maximumLineCount:       2
                elide:                  Text.ElideRight
                font.family:            Theme.fontFamilyUi
                font.pixelSize:         Math.round(13 * airframePage._k)
            }
        }
    }

    // What "Apply and Restart" does is said before it is pressed, and asked once more after it
    Rectangle {
        id:             applyBar
        z:              1
        visible:        !airframePage._custom
        anchors.left:   parent.left
        anchors.right:  parent.right
        anchors.bottom: parent.bottom
        height:         barLayout.implicitHeight + barLayout.y * 2
        radius:         Math.round(Theme.radiusStagedBar * airframePage._k)
        color:          Theme.stagedBarFill
        border.width:   1
        border.color:   Theme.glassEdge

        readonly property bool _narrow: width < 560 * airframePage._k

        // Clicks must not reach the page below
        MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons; onWheel: (wheel) => wheel.accepted = true }

        GridLayout {
            id:             barLayout
            x:              Math.round((applyBar._narrow ? 12 : 18) * airframePage._k)
            y:              Math.round((applyBar._narrow ? 9 : 13) * airframePage._k)
            width:          parent.width - x * 2
            columns:        applyBar._narrow ? 1 : 2
            columnSpacing:  Math.round(18 * airframePage._k)
            rowSpacing:     Math.round(10 * airframePage._k)

            ColumnLayout {
                Layout.fillWidth:       true
                Layout.preferredWidth:  1   // the texts wrap; they must not widen the bar
                spacing:                Math.round(5 * airframePage._k)

                component BarText: Text {
                    Layout.fillWidth:   true
                    textFormat:         Text.PlainText
                    wrapMode:           Text.WordWrap
                    color:              Theme.textPrimary
                    font.family:        Theme.fontFamilyUi
                    font.pixelSize:     Math.round((airframePage._tight ? 13.5 : 15) * airframePage._k)
                    font.weight:        Font.DemiBold
                }
                BarText {
                    objectName: "airframeSetup_inVehicle"
                    text:       airframePage._isSet ? qsTr("In the vehicle: %1").arg(controller.currentVehicleName) : qsTr("Airframe is not set.")
                    color:      airframePage._isSet ? Theme.textPrimary : Theme.warning
                }
                BarText {
                    objectName: "airframeSetup_chosen"
                    visible:    airframePage._picked
                    text:       qsTr("Chosen: %1").arg(airframePage._model)
                    color:      airframePage._differs ? Theme.telemetryAccent : Theme.textPrimary
                }
                BarText {
                    objectName:     "airframeSetup_warning"
                    text:           airframePage._tight ? qsTr("Resets the parameters.") : airframePage._warning
                    color:          Theme.warning
                    font.pixelSize: Math.round((airframePage._tight ? 13 : 13.5) * airframePage._k)
                    font.weight:    Font.Normal
                }
            }

            AbstractButton {
                id:                 applyButton
                objectName:         "airframeSetup_applyButton"
                Layout.fillWidth:   applyBar._narrow
                Layout.alignment:   Qt.AlignRight | Qt.AlignVCenter
                implicitHeight:     Math.max(Math.round(Theme.writeHeight * airframePage._k), applyText.contentHeight + Math.round(14 * airframePage._k))
                implicitWidth:      applyText.implicitWidth + Math.round(44 * airframePage._k)
                hoverEnabled:       !ScreenTools.isMobile
                focusPolicy:        Qt.TabFocus
                text:               qsTr("Apply and Restart")

                property bool primary: airframePage._picked

                onClicked: QGroundControl.showMessageDialog(airframePage, qsTr("Apply and Restart"),
                                                            (airframePage._picked ? qsTr("Chosen: %1").arg(airframePage._model) + "<br><br>" : "") +
                                                            qsTr("Clicking 'Apply' will save the changes you have made to your airframe configuration.<br><br>\
                                                                        All vehicle parameters other than Radio Calibration will be reset.<br><br>\
                                                                        Your vehicle will also be restarted in order to complete the process."),
                                                            Dialog.Apply | Dialog.Cancel,
                                                            function() { controller.changeAutostart() })

                background: Rectangle {
                    radius:         Math.round(Theme.radiusPrimary * airframePage._k)
                    color:          applyButton.primary ? (applyButton.pressed ? Qt.darker(Theme.brandPrimary, 1.2) : applyButton.hovered ? Qt.lighter(Theme.brandPrimary, 1.08) : Theme.brandPrimary)
                                                        : (applyButton.pressed || applyButton.hovered ? Theme.fieldHover : Theme.fieldFill)
                    border.width:   applyButton.primary ? 0 : 1
                    border.color:   Theme.fieldEdge
                    FocusRing { shown: applyButton.visualFocus; gap: -1 }
                }
                contentItem: Text {
                    id:                     applyText
                    text:                   applyButton.text
                    wrapMode:               Text.WordWrap
                    color:                  Theme.textPrimary
                    horizontalAlignment:    Text.AlignHCenter
                    verticalAlignment:      Text.AlignVCenter
                    font.family:            Theme.fontFamilyUi
                    font.pixelSize:         Math.round((airframePage._tight ? 13.5 : 15) * airframePage._k)
                    font.weight:            Font.DemiBold
                }
            }
        }
    }
}
