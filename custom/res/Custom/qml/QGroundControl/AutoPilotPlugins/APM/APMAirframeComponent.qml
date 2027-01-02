import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls
import QGroundControl.AutoPilotPlugins.APM

import Custom

/// ArduPilot frame page: the frames as drawings, beside them the one the vehicle has, with its motors.
/// A choice is written to the vehicle at once, as QGroundControl does; the vehicle uses it after a restart.
StagedSetupPage {
    id:             framePage
    pageComponent:  pageComponent

    Component {
        id: pageComponent

        Item {
            id:     page
            width:  availableWidth
            height: content.implicitHeight + framePage.bottomSpace

            readonly property real _k:          ScreenTools.defaultFontPixelHeight / 16
            readonly property bool _wide:       framePage.pageWidth >= 620 * _k
            readonly property bool _writing:    QGroundControl.corePlugin.stagedParameters.writing

            readonly property var  _frameClass: controller.getParameterFact(-1, "FRAME_CLASS")
            readonly property var  _frameType:  controller.getParameterFact(-1, "FRAME_TYPE", false)    // not on all Rover versions
            readonly property bool _copter:     controller.vehicle.multiRotor
            readonly property int  _classNow:   _frameClass ? Number(_frameClass.rawValue) : 0
            readonly property int  _typeNow:    _frameType ? Number(_frameType.rawValue) : -1

            readonly property var  _frames: {
                const list = []
                for (let i = 0; i < controller.frameClassModel.count; i++) {
                    list.push(controller.frameClassModel.get(i))
                }
                return list
            }
            readonly property var  _current:    _frames.find(frame => frame.frameClass === _classNow) || null
            /// Quad, Hexa, Octa, OctaQuad, Y6 and Tri first; a Rover has only a few frames
            readonly property var  _common:     _copter ? _frames.filter(frame => [1, 2, 3, 4, 5, 7].includes(frame.frameClass)) : _frames
            readonly property var  _rare:       _frames.filter(frame => !_common.includes(frame))
            readonly property bool _rareNow:    _current !== null && _rare.includes(_current)
            property bool          _more:       false
            /// Side by side; two when three would squeeze the drawings
            readonly property int  _columns:    framePage.pageWidth < 330 * _k ? 2 : 3

            /// Types of the present frame: those of QGroundControl, for a quad also the ones whose motors the app knows
            readonly property var  _types: {
                if (!_copter || !_frameType || !_current || !_current.frameTypeSupported) {
                    return []
                }
                const known = Array.from(_current.frameTypeEnumValues, Number)
                const quad = _classNow === 1 ? drawing.knownQuadTypes : []
                return Array.from(_frameType.enumValues, Number)
                            .map((value, i) => ({ value: value, text: _frameType.enumStrings[i] }))
                            .filter(type => known.includes(type.value) || quad.includes(type.value))
            }
            readonly property int    _typeIndex: _types.findIndex(type => type.value === _typeNow)
            /// As the vehicle names it, also when this page does not offer it
            readonly property string _typeText: {
                const i = _frameType ? Array.from(_frameType.enumValues, Number).indexOf(_typeNow) : -1
                return i >= 0 ? _frameType.enumStrings[i] : String(_typeNow)
            }

            function _name(frame) { return frame.name.replace(/_/g, " ") }
            function _choose(frame) {
                if (frame.frameClass === _classNow) {
                    return
                }
                if (_copter && _frameType && frame.defaultFrameType !== -1) {
                    _frameType.rawValue = frame.defaultFrameType
                }
                _frameClass.rawValue = frame.frameClass
            }

            APMAirframeComponentController { id: controller }

            component FrameTile: AbstractButton {
                id: tile

                required property var   modelData
                readonly property bool  current: modelData.frameClass === page._classNow

                objectName:         "apmAirframeBox_" + modelData.name
                Layout.fillWidth:       true
                Layout.preferredWidth:  1
                implicitHeight:     Math.round(126 * page._k)
                hoverEnabled:       !ScreenTools.isMobile
                focusPolicy:        Qt.TabFocus
                enabled:            !page._writing
                onClicked:          page._choose(modelData)
                Accessible.role:    Accessible.RadioButton
                Accessible.name:    page._name(modelData)
                Accessible.checked: current

                background: Rectangle {
                    radius:         Math.round(Theme.radiusCard * page._k)
                    color:          tile.current ? Theme.selectedFill : tile.pressed ? Theme.fieldHover : tile.hovered ? Theme.navSelectedFill : Theme.cardFill
                    border.width:   1
                    border.color:   tile.current ? Theme.textPrimary : Theme.fieldEdge
                    Behavior on color { ColorAnimation { duration: Theme.motionHover } }
                    FocusRing { shown: tile.visualFocus }
                }
                contentItem: Item {
                    FrameSketch {
                        anchors.top:                parent.top
                        anchors.topMargin:          Math.round(10 * page._k)
                        anchors.horizontalCenter:   parent.horizontalCenter
                        width:                      Math.round(Math.min(80 * page._k, tile.width - 12 * page._k))
                        height:                     width
                        visible:                    page._copter
                        frameClass:                 tile.modelData.frameClass
                    }
                    Image {
                        anchors.top:                parent.top
                        anchors.topMargin:          Math.round(10 * page._k)
                        anchors.horizontalCenter:   parent.horizontalCenter
                        width:                      Math.round(Math.min(80 * page._k, tile.width - 12 * page._k))
                        height:                     width
                        visible:                    !page._copter
                        source:                     page._copter ? "" : tile.modelData.imageResourceDefault
                        sourceSize.width:           width
                        fillMode:                   Image.PreserveAspectFit
                    }
                    Text {
                        anchors.bottom:         parent.bottom
                        anchors.bottomMargin:   Math.round(8 * page._k)
                        width:                  parent.width
                        horizontalAlignment:    Text.AlignHCenter
                        text:                   page._name(tile.modelData)
                        color:                  Theme.textPrimary
                        elide:                  Text.ElideRight
                        fontSizeMode:           Text.HorizontalFit
                        minimumPixelSize:       Math.round(11 * page._k)
                        font.family:            Theme.fontFamilyUi
                        font.pixelSize:         Math.round(14 * page._k)
                        font.weight:            tile.current ? Font.DemiBold : Font.Medium
                    }
                }
            }

            GridLayout {
                id:             content
                y:              Math.round(10 * page._k)
                width:          framePage.pageWidth
                columns:        page._wide ? 2 : 1
                columnSpacing:  Math.round(26 * page._k)
                rowSpacing:     Math.round(18 * page._k)

                ColumnLayout {
                    Layout.fillWidth:       true
                    Layout.preferredWidth:  1
                    Layout.alignment:       Qt.AlignTop
                    spacing:                Math.round(10 * page._k)

                    GridLayout {
                        Layout.fillWidth:   true
                        columns:            page._columns
                        columnSpacing:      Math.round(10 * page._k)
                        rowSpacing:         columnSpacing
                        Repeater {
                            model: page._common
                            FrameTile { }
                        }
                    }
                    SettingButton {
                        objectName: "moreFrames"
                        visible:    page._rare.length > 0 && !page._rareNow
                        text:       page._more ? qsTr("Fewer frames") : qsTr("More frames: %1").arg(page._rare.length)
                        onClicked:  page._more = !page._more
                    }
                    GridLayout {
                        Layout.fillWidth:   true
                        visible:            page._rare.length > 0 && (page._more || page._rareNow)
                        columns:            page._columns
                        columnSpacing:      Math.round(10 * page._k)
                        rowSpacing:         columnSpacing
                        Repeater {
                            model: page._rare
                            FrameTile { }
                        }
                    }
                }

                ColumnLayout {
                    Layout.fillWidth:       !page._wide
                    Layout.preferredWidth:  page._wide ? Math.round(280 * page._k) : 1
                    Layout.alignment:       Qt.AlignTop
                    spacing:                0

                    FrameSketch {
                        id:                     drawing
                        objectName:             "frameDrawing"
                        Layout.alignment:       Qt.AlignHCenter
                        Layout.preferredWidth:  Math.round(252 * page._k)
                        Layout.preferredHeight: Layout.preferredWidth
                        visible:                page._copter && page._current !== null
                        detailed:               true
                        frameClass:             page._classNow
                        frameType:              page._types.length > 0 ? page._typeNow : -1
                        typeName:               page._typeText
                    }
                    Text {
                        Layout.fillWidth:       true
                        Layout.topMargin:       Math.round(10 * page._k)
                        visible:                page._current !== null
                        text:                   page._current ? page._name(page._current) : ""
                        color:                  Theme.textPrimary
                        wrapMode:               Text.WordWrap
                        font.family:            Theme.fontFamilyUi
                        font.pixelSize:         Math.round(20 * page._k)
                        font.weight:            Font.DemiBold
                    }
                    ParamNote { visible: page._current === null; warning: true; text: qsTr("Airframe is currently not set.") }

                    ParamRow {
                        id:                 typeRow
                        Layout.fillWidth:   true
                        visible:            page._types.length > 0
                        label:              qsTr("Frame Type")
                        fact:               page._frameType

                        QGCComboBox {
                            id:                     typeList
                            objectName:             "frameType"
                            Layout.preferredWidth:  Math.round(176 * page._k)
                            leftPadding:            Math.round(14 * page._k)
                            enabled:                !page._writing
                            model:                  page._types.map(type => type.text)
                            currentIndex:           page._typeIndex
                            alternateText:          page._typeIndex < 0 ? page._typeText : ""
                            // The model resets the index
                            onModelChanged:         Qt.callLater(() => { typeList.currentIndex = Qt.binding(() => page._typeIndex) })
                            onActivated:            (index) => {
                                page._frameType.rawValue = page._types[index].value
                                typeList.currentIndex = Qt.binding(() => page._typeIndex)
                            }
                            Accessible.name:        typeRow.label
                        }
                    }
                    ParamNote {
                        objectName: "unusualType"
                        warning:    true
                        visible:    page._types.length > 0 && page._typeIndex < 0
                        text:       qsTr("This page does not know the type '%1' for this frame. It stays in the vehicle until you choose another one.").arg(page._typeText)
                    }
                    ParamNote {
                        visible:    drawing.visible && drawing.motorsKnown
                        text:       qsTr("Compare the numbers and the directions with your vehicle, then check every motor on its page.")
                    }
                    ParamNote { text: qsTr("A choice is written to the vehicle at once. Restart the vehicle after it.") }
                }
            }
        }
    }
}
