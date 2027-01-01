import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

import Custom

/// ArduPilot servo outputs: one line for each output in use, with its live output between its limits. The line opens to
/// the limits and the direction. Outputs without a function wait behind one button. Every change is staged.
StagedSetupPage {
    id:             configPage
    pageComponent:  pageComponent

    /// A limit or the trim of an output: name, number, and the value the vehicle still has
    component LimitCell: Column {
        id:         limitCell
        readonly property real _k: ScreenTools.defaultFontPixelHeight / 16
        property string label
        property var    fact
        spacing:    Math.round(4 * limitCell._k)
        visible:    fact !== null

        Text {
            height:         Math.round(18 * limitCell._k)     // the same for Georgian and Latin letters
            text:           limitCell.label
            color:          Theme.textOnGlass
            font.family:    Theme.fontFamilyUi
            font.pixelSize: Math.round(13 * limitCell._k)
        }
        ParamCell {
            width:              parent.width
            fact:               limitCell.fact
            Accessible.name:    limitCell.fact ? limitCell.fact.name : ""
        }
        ParamNowChip {
            fact:               limitCell.fact
            maximumTextWidth:   limitCell.width - Math.round(34 * limitCell._k)
        }
    }

    FactPanelController { id: controller }
    StagedFacts { id: stagedFacts; panel: controller }
    ServoOutputMonitorController { id: servoMonitor }

    Component {
        id: pageComponent

        Item {
            width:  availableWidth
            height: column.implicitHeight + configPage.bottomSpace

            readonly property var  _stage:  QGroundControl.corePlugin.stagedParameters
            readonly property real _k:      ScreenTools.defaultFontPixelHeight / 16
            property bool _showFree:        false
            /// Outputs of this vehicle, and those of them without a function
            readonly property var _functions:   Array.from({ length: 16 }, (none, i) => stagedFacts.fact("SERVO" + (i + 1) + "_FUNCTION")).filter(fact => fact !== null)
            readonly property int _free:        _functions.filter(fact => !_used(fact)).length

            /// It has a function in the vehicle, or gets one
            function _used(fact) {
                void(_stage.revision)
                void(fact.value)
                return Number(_stage.value(fact)) !== 0 || Number(_stage.vehicleValue(fact)) !== 0
            }

            Connections {
                target: servoMonitor
                function onServoValueChanged(servo, pwmValue) {
                    const item = servoRows.itemAt(servo)
                    if (item) {
                        item.pwm = pwmValue
                    }
                }
            }

            ColumnLayout {
                id:         column
                spacing:    0
                width:      configPage.pageWidth

                ParamSection {
                    Layout.fillWidth:       true
                    Layout.bottomMargin:    Math.round(6 * _k)
                    heading:                qsTr("Servo Outputs")
                }

                Repeater {
                    id:     servoRows
                    model:  16

                    Item {
                        id: servo
                        required property int index
                        readonly property string prefix:    "SERVO" + (index + 1) + "_"
                        readonly property var functionFact: stagedFacts.fact(prefix + "FUNCTION")
                        readonly property var minFact:      stagedFacts.fact(prefix + "MIN")
                        readonly property var trimFact:     stagedFacts.fact(prefix + "TRIM")
                        readonly property var maxFact:      stagedFacts.fact(prefix + "MAX")
                        readonly property var reversedFact: stagedFacts.fact(prefix + "REVERSED")
                        readonly property real low:         _number(minFact)
                        readonly property real high:        _number(maxFact)
                        readonly property bool reversed:    _number(reversedFact) > 0
                        readonly property bool narrow:      width < 560 * _k
                        property int  pwm:                  servoMonitor.servoValue(index)
                        property bool open:                 false

                        /// Staged value, or the vehicle's
                        function _number(fact) {
                            void(_stage.revision)
                            return fact ? Number((void(fact.value), _stage.value(fact))) : NaN
                        }

                        Layout.fillWidth:   true
                        visible:            functionFact !== null && (_showFree || _used(functionFact) || _free === _functions.length)
                        implicitHeight:     content.height

                        Rectangle {
                            width:  parent.width
                            height: 1
                            color:  Theme.rowDivider
                        }
                        Column {
                            id:     content
                            width:  parent.width

                            Item {
                                id:     line
                                width:  parent.width
                                height: Math.round((servo.narrow ? 102 : 60) * _k)

                                // The line opens with a click anywhere beside the list of functions
                                MouseArea {
                                    id:             lineMouse
                                    anchors.fill:   parent
                                    hoverEnabled:   !ScreenTools.isMobile
                                    onClicked:      servo.open = !servo.open
                                }
                                Text {
                                    width:                  Math.round(24 * _k)
                                    height:                 Math.round(60 * _k)
                                    verticalAlignment:      Text.AlignVCenter
                                    horizontalAlignment:    Text.AlignHCenter
                                    text:                   servo.index + 1
                                    color:                  Theme.textPrimary
                                    font.family:            Theme.fontFamilyUi
                                    font.pixelSize:         Math.round(15 * _k)
                                    font.weight:            Font.DemiBold
                                }
                                QGCComboBox {
                                    id:             functionCombo
                                    x:              Math.round(36 * _k)
                                    y:              Math.round(10 * _k)
                                    width:          servo.narrow ? expander.x - x - Math.round(6 * _k) : Math.round(214 * _k)
                                    height:         Math.round(40 * _k)
                                    leftPadding:    Math.round(14 * _k)
                                    enabled:        !_stage.writing
                                    model:          servo.functionFact ? servo.functionFact.enumStrings : []
                                    currentIndex:   _index()
                                    function _index() {
                                        const now = servo._number(servo.functionFact)
                                        return servo.functionFact ? Array.from(servo.functionFact.enumValues).findIndex(value => Number(value) === now) : -1
                                    }
                                    function _rebind() { Qt.callLater(() => { functionCombo.currentIndex = Qt.binding(() => functionCombo._index()) }) }
                                    onModelChanged: _rebind()
                                    onActivated:    (index) => { _stage.set(servo.functionFact, servo.functionFact.enumValues[index]); _rebind() }
                                    // enumIndex adds an "Unknown" entry when the vehicle holds a value that is not in the list
                                    Component.onCompleted:  if (servo.functionFact) { void(servo.functionFact.enumIndex) }
                                    Accessible.name:        qsTr("Function") + " " + (servo.index + 1)
                                }

                                // Output now, between the limits. All lines have the same scale, so that they can be compared
                                Item {
                                    id:     track
                                    x:      servo.narrow ? functionCombo.x : functionCombo.x + functionCombo.width + Math.round(22 * _k)
                                    y:      Math.round((servo.narrow ? 54 : 8) * _k)
                                    width:  pwmText.x - Math.round(14 * _k) - x
                                    height: Math.round(44 * _k)
                                    visible: !isNaN(servo.low) && !isNaN(servo.high)

                                    readonly property real from:    Math.min(800, servo.low)
                                    readonly property real to:      Math.max(2200, servo.high)
                                    function at(value) { return Math.max(0, Math.min(1, (value - from) / (to - from))) * width }

                                    Accessible.role:    Accessible.Indicator
                                    Accessible.name:    qsTr("Position") + " " + pwmText.text

                                    Rectangle {
                                        y:      Math.round(12 * _k)
                                        width:  parent.width
                                        height: Math.round(6 * _k)
                                        radius: height / 2
                                        color:  Theme.fieldFill
                                    }
                                    Rectangle {
                                        x:      track.at(servo.low)
                                        y:      Math.round(12 * _k)
                                        width:  Math.max(0, track.at(servo.high) - x)
                                        height: Math.round(6 * _k)
                                        radius: height / 2
                                        color:  Theme.meterTrack
                                    }
                                    // Limits and trim, under their place on the scale
                                    Repeater {
                                        model: [servo.minFact, servo.maxFact, servo.trimFact]
                                        Item {
                                            id: mark
                                            required property int index
                                            required property var modelData
                                            readonly property real value:   servo._number(modelData)
                                            readonly property bool staged:  { void(_stage.revision); return modelData ? _stage.contains(modelData) : false }
                                            readonly property bool isTrim:  index === 2
                                            visible:    !isNaN(value)
                                            x:          visible ? track.at(value) : 0
                                            Rectangle {
                                                visible:    mark.isTrim
                                                x:          -width / 2
                                                y:          Math.round(8 * _k)
                                                width:      Math.max(1, Math.round(1.5 * _k))
                                                height:     Math.round(14 * _k)
                                                color:      mark.staged ? Theme.telemetryAccent : Theme.textOnGlassQuiet
                                            }
                                            Text {
                                                id:             markText
                                                x:              Math.max(-mark.x, Math.min(track.width - mark.x - width, -width / 2))
                                                y:              Math.round(25 * _k)
                                                // The number of the trim gives way to those of the limits; its tick stays
                                                visible:        !mark.isTrim || Math.min(Math.abs(mark.x - track.at(servo.low)), Math.abs(mark.x - track.at(servo.high))) > width + Math.round(6 * _k)
                                                text:           mark.modelData ? _stage.numberText(mark.modelData, mark.value) : ""
                                                color:          mark.staged ? Theme.telemetryAccent : Theme.textOnGlassQuiet
                                                font.family:    Theme.fontFamilyUi
                                                font.pixelSize: Math.round(12 * _k)
                                                font.features:  { "tnum": 1 }
                                            }
                                        }
                                    }
                                    Rectangle {
                                        objectName: "now"
                                        visible:    servo.pwm > 0
                                        x:          track.at(servo.pwm) - width / 2
                                        y:          Math.round(15 * _k) - height / 2
                                        width:      Math.round(14 * _k)
                                        height:     width
                                        radius:     width / 2
                                        color:      Theme.textPrimary
                                    }
                                }
                                Text {
                                    id:                     pwmText
                                    // On a narrow page beside the scale, so that the name of the function keeps its room
                                    x:                      (servo.narrow ? line.width - Math.round(10 * _k) : expander.x - Math.round(4 * _k)) - width
                                    y:                      servo.narrow ? track.y - Math.round(5 * _k) : 0
                                    width:                  Math.round(44 * _k)
                                    height:                 Math.round((servo.narrow ? 40 : 60) * _k)
                                    verticalAlignment:      Text.AlignVCenter
                                    horizontalAlignment:    Text.AlignRight
                                    text:                   servo.pwm > 0 ? servo.pwm : Theme.emptyValue
                                    color:                  servo.pwm > 0 ? Theme.textPrimary : Theme.textOnGlassQuiet
                                    font.family:            Theme.fontFamilyUi
                                    font.pixelSize:         Math.round(15 * _k)
                                    font.weight:            Font.DemiBold
                                    font.features:          { "tnum": 1 }
                                }
                                AbstractButton {
                                    id:                 expander
                                    x:                  line.width - width
                                    y:                  Math.round(10 * _k)
                                    width:              Math.round(40 * _k)
                                    height:             width
                                    hoverEnabled:       !ScreenTools.isMobile
                                    focusPolicy:        Qt.TabFocus
                                    onClicked:          servo.open = !servo.open
                                    Accessible.name:    (servo.index + 1) + ": " + [qsTr("Min"), qsTr("Trim"), qsTr("Max"), qsTr("Reversed")].join(", ")
                                    Accessible.checkable: true
                                    Accessible.checked: servo.open

                                    background: Rectangle {
                                        radius: Math.round(Theme.radiusControl * _k)
                                        color:  expander.hovered || lineMouse.containsMouse ? Theme.fieldFill : "transparent"
                                        FocusRing { shown: expander.visualFocus }
                                    }
                                    contentItem: Item {
                                        QGCColoredImage {
                                            anchors.centerIn:   parent
                                            width:              Math.round(18 * _k)
                                            height:             width
                                            sourceSize.height:  height
                                            source:             "/InstrumentValueIcons/cheveron-down.svg"
                                            color:              Theme.textOnGlass
                                            rotation:           servo.open ? 180 : 0
                                            Behavior on rotation { NumberAnimation { duration: Theme.motionHover; easing.type: Easing.OutCubic } }
                                        }
                                    }
                                }
                            }

                            // What the closed line would hide
                            Row {
                                x:              functionCombo.x
                                spacing:        Math.round(10 * _k)
                                // Not from the visible of the children: inside a hidden row it is always false
                                visible:        functionStaged || showReversed
                                readonly property bool functionStaged: { void(_stage.revision); return servo.functionFact ? _stage.contains(servo.functionFact) : false }
                                readonly property bool showReversed:   !servo.open && (servo.reversed || reversedToggle.changed)
                                bottomPadding:  Math.round(10 * _k)
                                ParamNowChip { fact: servo.functionFact }
                                Text {
                                    visible:        parent.showReversed
                                    text:           qsTr("Reversed") + (servo.reversed ? "" : ": " + qsTranslate("ParamLimit", "Off"))
                                    color:          reversedToggle.changed ? Theme.telemetryAccent : Theme.textOnGlassQuiet
                                    font.family:    Theme.fontFamilyUi
                                    font.pixelSize: Math.round(13 * _k)
                                }
                            }
                            ParamNote {
                                x:          functionCombo.x
                                width:      parent.width - x
                                visible:    servo.low >= servo.high
                                warning:    true
                                text:       qsTranslate("PowerPage", "\"%1\" must be lower than \"%2\"").arg(qsTr("Min")).arg(qsTr("Max"))
                            }

                            Flow {
                                id:             limits
                                x:              functionCombo.x
                                width:          parent.width - x
                                visible:        servo.open
                                spacing:        Math.round(12 * _k)
                                bottomPadding:  Math.round(14 * _k)
                                readonly property int  columns:     servo.narrow ? 2 : 4
                                readonly property real cellWidth:   Math.floor((width - spacing * (columns - 1)) / columns)

                                LimitCell { width: limits.cellWidth; label: qsTr("Min");  fact: servo.minFact }
                                LimitCell { width: limits.cellWidth; label: qsTr("Trim"); fact: servo.trimFact }
                                LimitCell { width: limits.cellWidth; label: qsTr("Max");  fact: servo.maxFact }
                                Column {
                                    width:      limits.cellWidth
                                    spacing:    Math.round(4 * _k)
                                    visible:    servo.reversedFact !== null
                                    Text {
                                        height:         Math.round(18 * _k)
                                        text:           qsTr("Reversed")
                                        color:          Theme.textOnGlass
                                        font.family:    Theme.fontFamilyUi
                                        font.pixelSize: Math.round(13 * _k)
                                    }
                                    ToggleButton {
                                        id:                 reversedToggle
                                        on:                 servo.reversed
                                        changed:            { void(_stage.revision); return servo.reversedFact ? _stage.contains(servo.reversedFact) : false }
                                        enabled:            !_stage.writing
                                        onClicked:          _stage.set(servo.reversedFact, on ? 0 : 1)
                                        Accessible.name:    qsTr("Reversed") + " " + (servo.index + 1)
                                    }
                                }
                            }
                        }
                    }
                }

                SettingButton {
                    Layout.topMargin:   Math.round(14 * _k)
                    visible:            _free > 0 && _free < _functions.length
                    text:               _showFree ? qsTranslate("NtripServerSettings", "Hide") : qsTranslate("AppSettings", "Show all") + " (" + _functions.length + ")"
                    onClicked:          _showFree = !_showFree
                }
            }
        }
    }
}
