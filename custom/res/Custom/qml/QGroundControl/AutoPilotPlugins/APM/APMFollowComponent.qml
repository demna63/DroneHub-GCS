import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

import Custom

/// ArduPilot Follow Me: what it needs, where the vehicle keeps and where it looks. Changes are staged as on the other pages.
StagedSetupPage {
    id:             configPage
    pageComponent:  pageComponent

    FactPanelController {
        id: controller
        onMissingParametersAvailable: configPage.known++
    }
    StagedFacts { id: stagedFacts; panel: controller }

    /// Counts the arrivals of parameters: ArduPilot shows most of FOLL_* only once FOLL_ENABLE is on
    property int known: 0

    Component {
        id: pageComponent

        Item {
            id:     page
            width:  availableWidth
            height: column.implicitHeight + configPage.bottomSpace

            readonly property var  _stage:      QGroundControl.corePlugin.stagedParameters
            readonly property var  _units:      QGroundControl.unitsConversion
            readonly property bool _rover:      controller.vehicle.rover
            readonly property var  _needed:     ["FOLL_SYSID", "FOLL_OFS_X", "FOLL_OFS_Y", "FOLL_OFS_Z", "FOLL_OFS_TYPE", "FOLL_DIST_MAX"]
                                                    .concat(_rover ? [] : ["FOLL_ALT_TYPE", "FOLL_YAW_BEHAVE"])

            readonly property var  _enable:     _view("FOLL_ENABLE")
            readonly property bool _on:         !!_enable && _enable.rawValue === 1
            /// The vehicle has confirmed it
            readonly property bool _onInVehicle: { void(_stage.revision); return !!_enable && _vehicleRaw("FOLL_ENABLE") === 1 }
            readonly property bool _complete:   { void(configPage.known); return _needed.every(name => stagedFacts.fact(name) !== null) }
            readonly property bool _waiting:    _onInVehicle && !_complete

            readonly property int  _ownId:      QGroundControl.settingsManager.mavlinkSettings.gcsMavlinkSystemID.rawValue
            /// What keeps this page from describing the vehicle, in words
            readonly property var  _unsupported: !_complete ? [] : [
                _raw("FOLL_SYSID") !== _ownId ? qsTr("It follows system %1, and this ground station is %2").arg(_raw("FOLL_SYSID")).arg(_ownId) : "",
                _raw("FOLL_OFS_TYPE") !== 1 ? qsTr("The offsets are counted from north, not from the way of the ground station") : "",
                !_rover && _raw("FOLL_ALT_TYPE") !== 1 ? qsTr("The height is not counted from Home") : "",
                !_rover && ![0, 1, 3].includes(_raw("FOLL_YAW_BEHAVE")) ? qsTr("The vehicle turns as the ground station does") : ""
            ].filter(text => text !== "")
            readonly property bool _ready:      _on && _complete && _unsupported.length === 0

            // ---- the offsets as distance, angle and height, in metres and degrees
            readonly property real _x:          _raw("FOLL_OFS_X")
            readonly property real _y:          _raw("FOLL_OFS_Y")
            readonly property real _height:     -_raw("FOLL_OFS_Z")
            readonly property real _distance:   Math.round(Math.hypot(_x, _y) * 100) / 100
            /// At the distance 0 there is none: the last one stays
            property real          _angle:      0
            /// One offset is changed already and the other is not
            property bool          _placing:    false
            /// The missing parameters are asked for once
            property bool          _asked:      false
            /// Without any offset ArduPilot keeps the place that the vehicle has when it begins to follow
            readonly property bool _placed:     _x !== 0 || _y !== 0 || _height !== 0
            readonly property real _farthest:   _raw("FOLL_DIST_MAX")
            readonly property bool _tooFar:     _farthest > 0 && Math.hypot(_distance, _height) > _farthest

            on_XChanged: _readAngle()
            on_YChanged: _readAngle()
            on_WaitingChanged: _ask()
            Component.onCompleted: {
                _readAngle()
                _ask()
            }

            function _view(name) { return void(configPage.known), stagedFacts.view(name) }
            function _raw(name) { return _view(name)?.rawValue ?? 0 }
            function _vehicleRaw(name) {
                const fact = (void(configPage.known), stagedFacts.fact(name))
                return fact ? (void(_stage.revision), void(fact.value), Number(_stage.vehicleRawValue(fact))) : 0
            }
            function _staged(name) {
                const fact = (void(configPage.known), stagedFacts.fact(name))
                return void(_stage.revision), !!fact && _stage.contains(fact)
            }
            function _ask() {
                const first = _waiting && !_asked
                _asked = _waiting
                if (first) {
                    controller.getMissingParameters(_needed)
                }
            }
            function _degrees(x, y) { return (Math.round(Math.atan2(y, x) * 1800 / Math.PI) / 10 + 360) % 360 }
            function _readAngle() {
                if (!_placing && (_x !== 0 || _y !== 0)) {
                    _angle = _degrees(_x, _y)
                }
            }

            function _setRaw(name, value) {
                // Millimetres, so that distance and angle read back the same. -0 is 0
                return _stage.setRaw(stagedFacts.fact(name), Math.round(value * 1000) / 1000 + 0)
            }
            /// Returns why it was refused, "" when it was not. Both offsets change or none
            function _place(distance, angle) {
                const most = Number(_units.appSettingsHorizontalDistanceUnitsToMeters(stagedFacts.fact("FOLL_OFS_X").max))
                const x = Math.cos(angle * Math.PI / 180) * distance, y = Math.sin(angle * Math.PI / 180) * distance
                if (!(distance >= 0) || Math.abs(x) > most || Math.abs(y) > most) {
                    return qsTr("Up to %1").arg(_horizontal(most))
                }
                _angle = angle
                _placing = true
                const refused = _setRaw("FOLL_OFS_X", x) || _setRaw("FOLL_OFS_Y", y)
                _placing = false
                return refused
            }
            function _placeDefault() {
                _place(5, 45)
                _setRaw("FOLL_OFS_Z", _rover ? 0 : -5)
            }
            function _makeSupported() {
                _setRaw("FOLL_SYSID", _ownId)
                _setRaw("FOLL_OFS_TYPE", 1)
                if (!_rover) {
                    _setRaw("FOLL_ALT_TYPE", 1)
                    _setRaw("FOLL_YAW_BEHAVE", 1)
                }
                _placeDefault()
            }
            function _short(value) { return String(Number(Number(value).toFixed(1))) }
            function _horizontal(metres) { return `${_short(_units.metersToAppSettingsHorizontalDistanceUnits(metres))} ${_units.appSettingsHorizontalDistanceUnitsString}` }
            function _vertical(metres) { return `${_short(_units.metersToAppSettingsVerticalDistanceUnits(metres))} ${_units.appSettingsVerticalDistanceUnitsString}` }

            /// Number that stands for one or two offsets. It is white where the vehicle has it
            component OffsetNumber: ParamRow {
                id: number
                property string shown
                property string units
                property bool   changed: false
                property var    accept: null
                Layout.fillWidth:   true
                secondary:          true
                fact:               stagedFacts.fact("FOLL_OFS_X")
                onShownChanged: {
                    error = ""
                    _refresh()
                }
                function _refresh() {
                    if (!input.activeFocus || !input._edited) {
                        input.text = shown
                    }
                }
                ParamNumberInput {
                    id:         input
                    units:      number.units
                    enabled:    !number.stage.writing
                    invalid:    number.error !== ""
                    changed:    number.changed
                    accept: (text) => {
                        const refused = text === "" || isNaN(Number(text)) ? qsTr("Not a number") : number.accept(Number(text))
                        number._refresh()
                        number.error = refused
                        return refused === ""
                    }
                    Component.onCompleted:  number._refresh()
                    Accessible.name:        number.label
                }
            }

            ColumnLayout {
                id:         column
                spacing:    0
                width:      configPage.pageWidth

                ParamSwitch {
                    Layout.fillWidth:   true
                    label:              qsTr("Enable Follow Me")
                    fact:               stagedFacts.fact("FOLL_ENABLE")
                    description:        page._on && !page._onInVehicle ? qsTr("The rest shows after writing") : ""
                }
                ParamNote {
                    visible:    page._waiting
                    text:       qsTr("Waiting for Vehicle to update")
                }

                // ---- what it needs on this side
                ParamNote {
                    visible:    page._on && !QGroundControl.qgcPositionManger.gcsPosition.isValid
                    warning:    true
                    text:       qsTr("The ground station does not know its own position: the vehicle has nothing to follow")
                }
                ParamNote {
                    visible:    page._on && QGroundControl.settingsManager.appSettings.followTarget.rawValue === 0
                    warning:    true
                    text:       qsTr("This app does not send its position: \"Stream GCS Position\" in the settings is off")
                }

                // ---- settings that the page cannot describe
                ColumnLayout {
                    Layout.fillWidth:   true
                    visible:            page._on && page._unsupported.length > 0
                    spacing:            0

                    ParamNote {
                        warning:    true
                        text:       qsTr("The vehicle parameters required for follow me are currently set in a way which is not supported. Using follow with this setup may lead to unpredictable/hazardous results.")
                    }
                    Repeater {
                        model: page._unsupported
                        ParamNote {
                            required property string modelData
                            text: modelData
                        }
                    }
                    SettingButton {
                        objectName:         "followSetup_reset"
                        Layout.topMargin:   Math.round(ScreenTools.defaultFontPixelHeight * 0.4)
                        enabled:            !page._stage.writing
                        text:               qsTr("Reset To Supported Settings")
                        onClicked:          page._makeSupported()
                    }
                }

                // ---- place
                FollowSketch {
                    objectName:         "followSetup_sketch"
                    Layout.fillWidth:   true
                    Layout.topMargin:   Math.round(ScreenTools.defaultFontPixelHeight * 0.6)
                    visible:            page._ready
                    interactive:        !page._stage.writing
                    placed:             page._placed
                    distance:           page._distance
                    angle:              page._angle
                    altitude:           page._height
                    distanceText:       page._horizontal(page._distance)
                    altitudeText:       page._vertical(page._height)
                    placeStaged:        page._staged("FOLL_OFS_X") || page._staged("FOLL_OFS_Y")
                    altitudeStaged:     page._staged("FOLL_OFS_Z")
                    showAltitude:       !page._rover
                    facing:             !page._rover && page._raw("FOLL_YAW_BEHAVE") === 1
                    tooFar:             page._tooFar
                    onAngleChosen:      (angle) => page._place(page._distance, angle)
                }
                ParamNote {
                    visible:    page._ready && page._tooFar
                    warning:    true
                    text:       qsTr("The place is further than the farthest distance: the vehicle will not follow")
                }

                ParamSection {
                    Layout.fillWidth:   true
                    visible:            page._ready
                    heading:            qsTr("Vehicle Position")

                    ParamRow {
                        Layout.fillWidth:   true
                        label:              qsTr("Place")
                        fact:               page._complete ? stagedFacts.fact("FOLL_OFS_X") : null
                        secondary:          true
                        description:        page._placed ? "" : qsTr("The distance it has when it begins to follow")
                        SegmentSwitch {
                            objectName:     "followSetup_place"
                            enabled:        !page._stage.writing
                            options:        [qsTr("As it is"), qsTr("Chosen")]
                            current:        page._placed ? 1 : 0
                            onChosen:       (index) => {
                                if (index === 0) {
                                    ["FOLL_OFS_X", "FOLL_OFS_Y", "FOLL_OFS_Z"].forEach(name => page._setRaw(name, 0))
                                } else if (!page._placed) {
                                    page._placeDefault()
                                }
                            }
                        }
                    }
                    OffsetNumber {
                        objectName:     "followSetup_angle"
                        visible:        page._placed
                        label:          qsTr("Angle")
                        description:    qsTr("From the way of the ground station. While it stands, it can be counted from north")
                        units:          "deg"
                        shown:          page._short(page._angle)
                        changed:        page._degrees(page._vehicleRaw("FOLL_OFS_X"), page._vehicleRaw("FOLL_OFS_Y")) !== page._angle
                        accept:         (number) => page._place(page._distance, (number % 360 + 360) % 360)
                    }
                    OffsetNumber {
                        objectName:     "followSetup_distance"
                        visible:        page._placed
                        label:          qsTr("Distance")
                        units:          page._units.appSettingsHorizontalDistanceUnitsString
                        shown:          page._short(page._units.metersToAppSettingsHorizontalDistanceUnits(page._distance))
                        changed:        Math.abs(Math.hypot(page._vehicleRaw("FOLL_OFS_X"), page._vehicleRaw("FOLL_OFS_Y")) - page._distance) > 0.02
                        accept:         (number) => page._place(page._units.appSettingsHorizontalDistanceUnitsToMeters(number), page._angle)
                    }
                    OffsetNumber {
                        objectName:     "followSetup_height"
                        visible:        page._placed && !page._rover
                        label:          qsTr("Height")
                        description:    qsTr("Above Home, not above you: if you walk uphill, the vehicle does not climb")
                        units:          page._units.appSettingsVerticalDistanceUnitsString
                        shown:          page._short(page._units.metersToAppSettingsVerticalDistanceUnits(page._height))
                        changed:        page._staged("FOLL_OFS_Z")
                        accept:         (number) => number < 0 ? qsTr("Not below Home") : page._setRaw("FOLL_OFS_Z", -page._units.appSettingsVerticalDistanceUnitsToMeters(number))
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        divider:            true
                        label:              qsTr("Farthest distance")
                        fact:               page._complete ? stagedFacts.fact("FOLL_DIST_MAX") : null
                        description:        qsTr("Further away it stops following. 0: no limit")
                    }
                }
                ParamSection {
                    Layout.fillWidth:   true
                    visible:            page._ready && !page._rover
                    heading:            qsTr("Point Vehicle")

                    ParamOptions {
                        Layout.fillWidth:   true
                        label:              qsTr("Direction")
                        fact:               page._complete && !page._rover ? stagedFacts.fact("FOLL_YAW_BEHAVE") : null
                        raw:                true
                        options: [
                            { text: qsTr("Maintain current vehicle orientation"), value: 0, on: page._raw("FOLL_YAW_BEHAVE") === 0 },
                            { text: qsTr("Point at ground station location"), value: 1, on: page._raw("FOLL_YAW_BEHAVE") === 1 },
                            { text: qsTr("Same direction as ground station movement"), value: 3, on: page._raw("FOLL_YAW_BEHAVE") === 3 }
                        ]
                    }
                }
            }
        }
    }
}
