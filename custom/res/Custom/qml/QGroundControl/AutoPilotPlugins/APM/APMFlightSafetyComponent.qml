import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

import Custom

/// ArduPilot flight safety: the way home, the fence and the checks before arming. Upstream generates this file from
/// VehicleConfig/APMFlightSafety.VehicleConfig.json; the section names come from there, so the sidebar and the page say the same.
StagedSetupPage {
    id:             configPage
    pageComponent:  pageComponent

    FactPanelController { id: controller }
    StagedFacts { id: stagedFacts; panel: controller }

    Component {
        id: pageComponent

        Item {
            id:     page
            width:  availableWidth
            height: column.implicitHeight + configPage.bottomSpace

            /// One section of the sidebar, or "" for the whole page
            property string sectionIdFilter: ""

            readonly property var    _stage:    QGroundControl.corePlugin.stagedParameters
            readonly property bool   _copter:   controller.vehicle.multiRotor
            readonly property bool   _plane:    controller.vehicle.fixedWing

            /// Height of the return: of the plane -1 and of the copter 0 mean "where it is"
            readonly property string _returnName:   _plane ? "RTL_ALTITUDE" : "RTL_ALT_M"
            readonly property var    _return:       stagedFacts.view(_returnName)
            readonly property bool   _returnSet:    !!_return && (_plane ? _return.value >= 0 : _return.value > 0)
            /// Older firmware counts in centimetres
            readonly property bool   _inCentimetres: /^cm/.test(_units(_returnName))
            readonly property real   _usualReturn:  (_plane ? 100 : 15) * (_inCentimetres ? 100 : 1)
            readonly property var    _loiter:       stagedFacts.view("RTL_LOIT_TIME")
            readonly property var    _finalHeight:  stagedFacts.view("RTL_ALT_FINAL_M")

            readonly property var    _fence:        stagedFacts.view("FENCE_ENABLE")
            readonly property var    _fenceType:    stagedFacts.view("FENCE_TYPE")
            readonly property var    _fenceAction:  stagedFacts.view("FENCE_ACTION")
            readonly property var    _fenceReturn:  stagedFacts.view("FENCE_RET_ALT")
            readonly property bool   _fenceOn:      !!_fence && _fence.rawValue !== 0
            readonly property bool   _fenceReturns: _plane && !!_fenceAction && [1, 8].includes(_fenceAction.rawValue)
            /// The return may go up to here (ArduCopter: get_safe_alt_max), in metres
            readonly property real   _safeCeiling:  _limit(1) ? _metres("FENCE_ALT_MAX") - (_copter ? _metres("FENCE_MARGIN") : 0) : NaN
            readonly property bool   _overFence:    _returnSet && _metres(_returnName) > _safeCeiling

            readonly property var    _oldChecks:    stagedFacts.view("ARMING_CHECK")
            readonly property var    _skipped:      stagedFacts.view("ARMING_SKIPCHK")

            function _t(text) { return qsTranslate("APMFlightSafety.VehicleConfig.json", text) }
            function _units(name) { return stagedFacts.fact(name)?.units ?? "" }
            function _staged(name) {
                const fact = stagedFacts.fact(name)
                return void(_stage.revision), !!fact && _stage.contains(fact)
            }
            /// Number with its unit, as it will be after writing
            function _amount(name) {
                const fact = stagedFacts.fact(name)
                if (!fact) {
                    return ""
                }
                return `${(void(_stage.revision), void(fact.value), _stage.numberText(fact, _stage.value(fact)))} ${fact.units}`.trim()
            }
            /// To compare heights: of one unit, except that the old return height is in centimetres
            function _metres(name) {
                const view = stagedFacts.view(name)
                return view ? view.rawValue / (/^cm/.test(_units(name)) ? 100 : 1) : 0
            }
            /// This limit of the fence is on
            function _limit(bit) { return _fenceOn && !!_fenceType && (_fenceType.rawValue & bit) !== 0 }
            function _limitStaged(bit, name) {
                return _staged(name) || _staged("FENCE_ENABLE") || stagedFacts.differs(() => !!_fenceType && (_fenceType.rawValue & bit) !== 0)
            }
            function _flagNames(fact, flags) {
                return fact ? Array.from(fact.bitmaskStrings).filter((name, index) => (flags & Number(fact.bitmaskValues[index])) !== 0) : []
            }

            function sectionVisible(sectionId) { return sectionId === "Arming Checks" || _copter || _plane }
            function _shown(sectionId) { return sectionVisible(sectionId) && (sectionIdFilter === "" || sectionIdFilter === sectionId) }

            ColumnLayout {
                id:         column
                spacing:    0
                width:      configPage.pageWidth

                // ---- the way home and the fence, drawn
                ReturnSketch {
                    objectName:             "flightSafetySetup_sketch"
                    Layout.fillWidth:       true
                    Layout.topMargin:       Math.round(ScreenTools.defaultFontPixelHeight * 0.5)
                    visible:                (page._shown("Return to Launch") || page._shown("GeoFence")) && !!page._return
                    returnAltitude:         page._returnSet ? page._metres(page._returnName) : 0
                    returnText:             page._returnSet ? qsTr("Returns at %1").arg(page._amount(page._returnName)) : qsTr("Returns at its height")
                    returnStaged:           page._staged(page._returnName)
                    lands:                  page._copter
                    homeStaged:             page._staged("RTL_LOIT_TIME") || page._staged("RTL_ALT_FINAL_M") || page._staged("LAND_SPD_MS") || page._staged("RTL_AUTOLAND")
                    homeText: {
                        if (page._plane) {
                            const landing = stagedFacts.view("RTL_AUTOLAND")
                            return landing && [1, 2, 4].includes(landing.rawValue) ? qsTr("Then lands by the mission") : qsTr("Circles and does not land")
                        }
                        const wait = page._loiter && page._loiter.rawValue > 0 ? qsTr("Waits %1 s").arg(page._loiter.rawValue / 1000) + "\n" : ""
                        return wait + (page._finalHeight && page._finalHeight.rawValue > 0 ? qsTr("Stays at %1").arg(page._amount("RTL_ALT_FINAL_M"))
                                                                                            : qsTr("Lands at %1").arg(page._amount("LAND_SPD_MS")))
                    }
                    ceiling:                page._limit(1) ? page._metres("FENCE_ALT_MAX") : NaN
                    ceilingText:            qsTr("Fence %1").arg(page._amount("FENCE_ALT_MAX"))
                    ceilingStaged:          page._limitStaged(1, "FENCE_ALT_MAX")
                    floorHeight:            page._limit(8) ? page._metres("FENCE_ALT_MIN") : NaN
                    floorText:              qsTr("Not below %1").arg(page._amount("FENCE_ALT_MIN"))
                    floorStaged:            page._limitStaged(8, "FENCE_ALT_MIN")
                    radiusText:             page._limit(2) ? qsTr("Radius %1").arg(page._amount("FENCE_RADIUS")) : ""
                    radiusStaged:           page._limitStaged(2, "FENCE_RADIUS")
                }
                ParamNote {
                    visible:    page._overFence && (page._shown("Return to Launch") || page._shown("GeoFence"))
                    warning:    true
                    text:       page._copter ? qsTr("The fence is lower than the return altitude: the vehicle returns at %1 m").arg(Number(page._safeCeiling.toFixed(1)))
                                             : qsTr("The fence is lower than the return altitude: on the way home the vehicle would break it")
                }

                // ---- return
                ParamSection {
                    Layout.fillWidth:   true
                    visible:            page._shown("Return to Launch")
                    heading:            page._t("Return to Launch")

                    ParamOptions {
                        Layout.fillWidth:   true
                        label:              page._t("Return altitude:")
                        fact:               stagedFacts.fact(page._returnName)
                        raw:                true
                        options: [
                            { text: page._t("Return at current altitude"), value: page._plane ? -1 : 0, on: !!page._return && !page._returnSet },
                            // Chosen again it keeps the number that is there
                            { text: page._t("Return at specified altitude"), value: page._returnSet ? page._return.rawValue : page._usualReturn, on: page._returnSet }
                        ]
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        secondary:          true
                        label:              page._t("Return altitude")
                        fact:               stagedFacts.fact(page._returnName)
                        visible:            fact !== null && page._returnSet
                        description:        page._plane ? qsTr("Above home") : qsTr("Above home, at least. If it flies higher, it does not come down for the way")
                    }

                    // Copter
                    ParamSwitch {
                        Layout.fillWidth:   true
                        divider:            true
                        label:              page._t("Loiter above Home")
                        fact:               page._copter ? stagedFacts.fact("RTL_LOIT_TIME") : null
                        custom:             true
                        checked:            _isOn()
                        changed:            stagedFacts.differs(_isOn)
                        description:        checked ? qsTr("Time to take over before it comes down") : qsTr("Off: it comes down at once")
                        // 5 s is the value of ArduCopter. Upstream sets 60, which is 60 ms
                        onToggled:          (checked) => stagedFacts.toggle("RTL_LOIT_TIME = 0", checked, _isOn, () => { page._loiter.rawValue = 5000 }, () => { page._loiter.rawValue = 0 })
                        function _isOn()    { return !!page._loiter && page._loiter.rawValue > 0 }
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        secondary:          true
                        label:              page._t("Loiter time")
                        fact:               page._copter ? stagedFacts.fact("RTL_LOIT_TIME") : null
                        visible:            fact !== null && page._loiter.rawValue > 0
                        description:        visible ? qsTr("%1 s").arg(page._loiter.rawValue / 1000) : ""
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        divider:            true
                        label:              page._t("Final land stage altitude")
                        fact:               page._copter ? stagedFacts.fact("RTL_ALT_FINAL_M") : null
                        description:        Number(value) > 0 ? qsTr("It stays at this height and does not land") : qsTr("0: it lands")
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        label:              page._t("Final land stage descent speed")
                        fact:               page._copter ? stagedFacts.fact("LAND_SPD_MS") : null
                    }

                    // Plane
                    ParamNumber {
                        Layout.fillWidth:   true
                        divider:            true
                        label:              page._t("Loiter radius")
                        fact:               page._plane ? stagedFacts.fact("RTL_RADIUS") : null
                        description:        page._t("0 = use Waypoint Loiter Radius (WP_LOITER_RAD), negative = counter-clockwise")
                    }
                    ParamChoice {
                        Layout.fillWidth:   true
                        label:              page._t("Auto land after RTL")
                        fact:               page._plane ? stagedFacts.fact("RTL_AUTOLAND") : null
                        description:        Number(value) === 0 ? qsTr("It circles above home until someone takes over") : qsTr("The mission needs DO_LAND_START")
                    }
                }

                // ---- fence
                ColumnLayout {
                    Layout.fillWidth:   true
                    Layout.topMargin:   Math.round(ScreenTools.defaultFontPixelHeight * 1.1)
                    visible:            page._shown("GeoFence")
                    spacing:            0

                    ParamSwitch {
                        Layout.fillWidth:   true
                        heading:            true
                        label:              page._t("GeoFence")
                        fact:               stagedFacts.fact("FENCE_ENABLE")
                        readonly property bool _empty: checked && !!page._fenceType && page._fenceType.rawValue === 0
                        caution:            !checked || _empty
                        description:        _empty ? qsTr("No boundary is chosen, so the fence holds nothing") : checked ? "" : qsTr("Off: nothing stops the vehicle from flying too high or too far")
                    }
                    ParamChoice {
                        Layout.fillWidth:   true
                        label:              page._t("Breach action")
                        fact:               stagedFacts.fact("FENCE_ACTION")
                        visible:            fact !== null && page._fenceOn
                        caution:            Number(value) === 0
                        description:        caution ? qsTr("The vehicle only reports and flies on") : ""
                    }
                    ParamSwitch {
                        Layout.fillWidth:   true
                        Layout.leftMargin:  ScreenTools.defaultFontPixelWidth * 2
                        label:              page._t("Custom return altitude")
                        fact:               page._plane ? stagedFacts.fact("FENCE_RET_ALT") : null
                        visible:            fact !== null && page._fenceOn && page._fenceReturns
                        custom:             true
                        checked:            _isOn()
                        changed:            stagedFacts.differs(_isOn)
                        onToggled:          (checked) => stagedFacts.toggle("FENCE_RET_ALT = 0", checked, _isOn,
                                                () => { page._fenceReturn.rawValue = page._metres(page._returnName) > 0 ? Math.round(page._metres(page._returnName)) : 100 },
                                                () => { page._fenceReturn.rawValue = 0 })
                        function _isOn()    { return !!page._fenceReturn && page._fenceReturn.value > 0 }
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        Layout.leftMargin:  ScreenTools.defaultFontPixelWidth * 2
                        secondary:          true
                        label:              page._t("Return altitude")
                        fact:               page._plane ? stagedFacts.fact("FENCE_RET_ALT") : null
                        visible:            fact !== null && page._fenceOn && page._fenceReturns && page._fenceReturn.value > 0
                    }
                    ParamSwitch {
                        Layout.fillWidth:   true
                        Layout.leftMargin:  ScreenTools.defaultFontPixelWidth * 2
                        label:              page._t("Return to nearest rally point")
                        fact:               page._plane ? stagedFacts.fact("FENCE_RET_RALLY") : null
                        visible:            fact !== null && page._fenceOn && page._fenceReturns
                    }

                    ParamSwitch {
                        Layout.fillWidth:   true
                        divider:            true
                        label:              page._t("Maximum Altitude")
                        fact:               stagedFacts.fact("FENCE_TYPE")
                        bitMask:            1
                        visible:            fact !== null && page._fenceOn
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        label:              page._t("Maximum altitude")
                        fact:               stagedFacts.fact("FENCE_ALT_MAX")
                        visible:            fact !== null && page._limit(1)
                    }
                    ParamSwitch {
                        Layout.fillWidth:   true
                        divider:            true
                        label:              page._t("Circle centered on Home")
                        fact:               stagedFacts.fact("FENCE_TYPE")
                        bitMask:            2
                        visible:            fact !== null && page._fenceOn
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        label:              page._t("Circle radius")
                        fact:               stagedFacts.fact("FENCE_RADIUS")
                        visible:            fact !== null && page._limit(2)
                    }
                    ParamSwitch {
                        Layout.fillWidth:   true
                        divider:            true
                        label:              page._t("Minimum Altitude")
                        fact:               stagedFacts.fact("FENCE_TYPE")
                        bitMask:            8
                        visible:            fact !== null && page._fenceOn
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        label:              page._t("Minimum altitude")
                        fact:               stagedFacts.fact("FENCE_ALT_MIN")
                        visible:            fact !== null && page._limit(8)
                    }
                    ParamSwitch {
                        Layout.fillWidth:   true
                        divider:            true
                        label:              page._t("Inclusion/Exclusion Circles+Polygons")
                        fact:               stagedFacts.fact("FENCE_TYPE")
                        bitMask:            4
                        visible:            fact !== null && page._fenceOn
                        description:        qsTr("Drawn in the plan")
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        divider:            true
                        label:              page._t("Fence margin")
                        fact:               stagedFacts.fact("FENCE_MARGIN")
                        visible:            fact !== null && page._fenceOn
                        description:        qsTr("The vehicle keeps this distance from the boundary")
                    }
                    ParamChoice {
                        Layout.fillWidth:   true
                        label:              page._t("Auto-enable")
                        fact:               stagedFacts.fact("FENCE_AUTOENABLE")
                        visible:            fact !== null && page._fenceOn
                    }
                }

                // ---- checks before arming
                ParamSection {
                    Layout.fillWidth:   true
                    visible:            page._shown("Arming Checks")
                    heading:            page._t("Arming Checks")

                    ParamNote {
                        warning:    true
                        text:       page._t("Warning: Skipping arming checks can lead to loss of Vehicle control.")
                    }
                    ParamNote {
                        objectName: "flightSafetySetup_checks"
                        visible:    !!(page._oldChecks || page._skipped)
                        // Bit 0 of ARMING_CHECK means all of them
                        readonly property var _skippedNames: page._oldChecks || !page._skipped ? [] : page._flagNames(stagedFacts.fact("ARMING_SKIPCHK"), page._skipped.rawValue)
                        warning:    page._oldChecks ? (page._oldChecks.rawValue & 1) === 0 : !!page._skipped && page._skipped.rawValue !== 0
                        text:       !warning ? qsTr("All checks run before arming")
                                             : !page._oldChecks ? qsTr("Skipped: %1").arg(_skippedNames.join(", ") || page._skipped.rawValue)
                                             : page._oldChecks.rawValue === 0 ? qsTr("No check runs before arming") : qsTr("Only the chosen checks run before arming")
                    }
                    ParamFlags {
                        Layout.fillWidth:   true
                        label:              page._t("Arming checks")
                        fact:               stagedFacts.fact("ARMING_CHECK")
                        firstEntryIsAll:    true
                    }
                    ParamFlags {
                        Layout.fillWidth:   true
                        label:              page._t("Skip arming checks")
                        fact:               page._oldChecks ? null : stagedFacts.fact("ARMING_SKIPCHK")
                    }
                }
            }
        }
    }
}
