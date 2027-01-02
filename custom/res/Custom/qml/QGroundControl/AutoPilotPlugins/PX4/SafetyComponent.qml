import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

import Custom

/// PX4 safety: first one list of what the vehicle does in each case, then the rows that set it up, and the way home and the fence
/// drawn. Upstream generates this file from VehicleConfig/Safety.VehicleConfig.json; the section names come from there, so the
/// sidebar and the page say the same.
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

            readonly property var    _stage:            QGroundControl.corePlugin.stagedParameters
            readonly property var    _overlay:          QGroundControl.settingsManager.flyViewSettings.showObstacleDistanceOverlay
            /// A multicopter comes down where it is above home; anything with wings circles there first
            readonly property bool   _hovers:           !controller.vehicle.fixedWing && !controller.vehicle.vtol
            readonly property real   _gap:              Math.round(ScreenTools.defaultFontPixelHeight * 1.1)

            readonly property var    _battery:          stagedFacts.view("COM_LOW_BAT_ACT")
            readonly property var    _radio:            stagedFacts.view("NAV_RCL_ACT")
            readonly property var    _station:          stagedFacts.view("NAV_DLL_ACT")
            readonly property var    _fence:            stagedFacts.view("GF_ACTION")
            readonly property var    _radius:           stagedFacts.view("GF_MAX_HOR_DIST")
            readonly property var    _ceiling:          stagedFacts.view("GF_MAX_VER_DIST")
            readonly property var    _distance:         stagedFacts.view("CP_DIST")
            readonly property var    _delay:            stagedFacts.view("RTL_LAND_DELAY")
            readonly property var    _disarm:           stagedFacts.view("COM_DISARM_LAND")
            /// COM_RC_IN_MODE 4: the vehicle listens to no sticks, so it cannot lose them
            readonly property bool   _noSticks:         stagedFacts.view("COM_RC_IN_MODE")?.rawValue === 4
            readonly property bool   _batteryActs:      !!_battery && _battery.rawValue !== 0
            readonly property bool   _ceilingOn:        !!_ceiling && _ceiling.rawValue > 0
            readonly property bool   _radiusOn:         !!_radius && _radius.rawValue > 0
            readonly property bool   _fenceActs:        !!_fence && _fence.rawValue > 1
            readonly property bool   _overFence:        _fenceActs && _ceilingOn && _rawOf("RTL_RETURN_ALT") > _ceiling.rawValue

            // ---- names of the actions; the parameters' own lists are not translated
            readonly property var _batteryActions:  ({ 0: qsTr("Only a warning"), 1: qsTr("Return"), 2: qsTr("Land"), 3: qsTr("Return at critical, land at emergency"),
                                                       5: qsTr("The same, without watching the flight time left") })
            readonly property var _linkActions:     ({ 0: qsTr("Does nothing"), 1: qsTr("Hold"), 2: qsTr("Return"), 3: qsTr("Land"), 5: qsTr("Terminate"), 6: qsTr("Disarm") })
            /// 7, "Hold mode (no failsafe)", is a mode change of PX4 (Commander::manualControlLossModeSwitch) and only for the radio
            readonly property var _radioActions:    Object.assign({ 7: qsTr("Hold, only when flown by hand") }, _linkActions)
            readonly property var _fenceActions:    ({ 0: qsTr("Does nothing"), 1: qsTr("Only a warning"), 2: qsTr("Hold"), 3: qsTr("Return"), 4: qsTr("Terminate"), 5: qsTr("Land") })
            readonly property var _exceptionNames:  [qsTr("Mission"), qsTr("the other automatic modes"), qsTr("Offboard"), qsTr("external modes"), qsTr("Altitude Cruise")]

            function _t(text) { return qsTranslate("Safety.VehicleConfig.json", text) }
            function _rawOf(name) { return stagedFacts.view(name)?.rawValue ?? NaN }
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
            /// The choices of the parameter, in our words where we have them
            function _options(name, names) {
                const fact = stagedFacts.fact(name)
                if (!fact) {
                    return []
                }
                const now = stagedFacts.view(name).rawValue
                const options = Array.from(fact.enumValues, (value, index) => ({ text: names[value] ?? fact.enumStrings[index], value: Number(value), on: Number(value) === now }))
                // What the vehicle has is shown, even if the list does not know it
                return options.some(option => option.on) ? options : options.concat([{ text: names[now] ?? String(now), value: now, on: true }])
            }
            /// Names of the modes in which a lost link starts nothing
            function _exceptions(name) {
                const flags = _rawOf(name)
                return _exceptionNames.filter((text, bit) => (flags & (1 << bit)) !== 0)
            }
            /// The motors stop in the air
            function _falls(view, values) { return !!view && values.includes(view.rawValue) }
            function _consequence(view, falling, quiet) {
                return _falls(view, falling) ? qsTr("The motors stop at once and the vehicle falls") : !!view && view.rawValue <= quiet ? qsTr("The vehicle flies on") : ""
            }

            function sectionVisible(sectionId) { return true }
            function _shown(sectionId) { return sectionIdFilter === "" || sectionIdFilter === sectionId }

            /// Brings a section of the whole page to the top of the window
            function _scrollTo(sectionId) {
                const section = Array.from(column.children).find(item => item.sectionId === sectionId)
                let view = page.parent
                while (view && view.contentY === undefined) {
                    view = view.parent
                }
                if (section && view) {
                    view.contentY = Math.max(0, Math.min(view.contentHeight - view.height, section.mapToItem(view.contentItem, 0, 0).y))
                }
            }

            /// What PX4 does (Failsafe::checkStateAndMode). A change that waits counts, so the list says what will happen once it is written
            readonly property var _rows: {
                const rows = []
                const except = names => names.length > 0 ? qsTr("Except: %1").arg(names.join(", ")) : ""
                if (_battery) {
                    const below = name => qsTr("Below %1").arg(_amount(name)), act = _battery.rawValue, id = "Low Battery Failsafe"
                    const critical = [1, 3, 5].includes(act) ? qsTr("Return") : act === 2 ? qsTr("Land") : qsTr("Only a warning")
                    const emergency = [2, 3, 5].includes(act) ? qsTr("Land") : act === 1 ? qsTr("Return") : qsTr("Only a warning")
                    rows.push({ id: id, event: qsTr("Battery low"), when: below("BAT_LOW_THR"), action: qsTr("Only a warning"), staged: _staged("BAT_LOW_THR") },
                              { id: id, event: qsTr("Battery critical"), when: below("BAT_CRIT_THR"), action: critical, warning: !_batteryActs,
                                staged: _staged("COM_LOW_BAT_ACT") || _staged("BAT_CRIT_THR") },
                              { id: id, event: qsTr("Battery in emergency"), when: below("BAT_EMERGEN_THR"), action: emergency, warning: !_batteryActs,
                                staged: _staged("COM_LOW_BAT_ACT") || _staged("BAT_EMERGEN_THR") })
                }
                if (_radio) {
                    const act = _radio.rawValue
                    rows.push({ id: "RC/Joystick Loss Failsafe", event: qsTr("Radio or joystick lost"), when: _noSticks ? "" : qsTr("No sticks for %1").arg(_amount("COM_RC_LOSS_T")),
                                action: _noSticks ? qsTr("Never noticed: sticks are switched off") : _radioActions[act] ?? String(act),
                                warning: _noSticks || [0, 7].includes(act) || _falls(_radio, [5, 6]),
                                except: _noSticks || act === 0 ? "" : act === 7 ? qsTr("In the automatic modes it flies on") : except(_exceptions("COM_RCL_EXCEPT")),
                                staged: _staged("NAV_RCL_ACT") || _staged("COM_RC_LOSS_T") || _staged("COM_RC_IN_MODE") || _staged("COM_RCL_EXCEPT") })
                }
                if (_station) {
                    const act = _station.rawValue
                    rows.push({ id: "Data Link Loss Failsafe", event: qsTr("This station lost"), when: act === 0 ? "" : qsTr("No contact for %1").arg(_amount("COM_DL_LOSS_T")),
                                action: _linkActions[act] ?? String(act), warning: act === 0 || _falls(_station, [5, 6]),
                                except: act === 0 ? "" : except(_exceptions("COM_DLL_EXCEPT").concat([qsTr("while landing")])),
                                staged: _staged("NAV_DLL_ACT") || _staged("COM_DL_LOSS_T") || _staged("COM_DLL_EXCEPT") })
                }
                if (_fence) {
                    const act = _fence.rawValue
                    const limits = [_radiusOn ? qsTr("Farther than %1").arg(_amount("GF_MAX_HOR_DIST")) : "", _ceilingOn ? qsTr("Higher than %1").arg(_amount("GF_MAX_VER_DIST")) : ""].filter(text => text !== "")
                    rows.push({ id: "Geofence Failsafe", event: qsTr("Fence crossed"), when: limits.length > 0 ? limits.join(", ") : qsTr("Only the fence of the plan"),
                                action: _fenceActions[act] ?? String(act), warning: !_fenceActs || _falls(_fence, [4]),
                                staged: _staged("GF_ACTION") || _staged("GF_MAX_HOR_DIST") || _staged("GF_MAX_VER_DIST") })
                }
                return rows
            }

            component Section: ParamSection {
                property string sectionId
                Layout.fillWidth:   true
                visible:            page._shown(sectionId)
                heading:            page._t(sectionId)
            }
            component Choice: ParamOptions {
                property var names: ({})
                Layout.fillWidth:   true
                raw:                true
                options:            fact ? page._options(fact.name, names) : []
            }
            component Amount: ParamNumber {
                Layout.fillWidth:   true
            }
            /// A limit that is a number above zero, or off
            component LimitSwitch: ParamSwitch {
                id: limit
                required property var view
                required property var switchOn
                required property var switchOff
                Layout.fillWidth:   true
                divider:            true
                custom:             true
                checked:            _isOn()
                changed:            stagedFacts.differs(_isOn)
                onToggled:          (checked) => stagedFacts.toggle(fact.name + " = 0", checked, _isOn, switchOn, switchOff)
                function _isOn()    { return !!view && view.rawValue > 0 }
            }

            ColumnLayout {
                id:         column
                spacing:    0
                width:      configPage.pageWidth

                FailsafeBoard {
                    objectName:         "safetySetup_board"
                    Layout.fillWidth:   true
                    visible:            page.sectionIdFilter === ""
                    rows:               page._rows
                    onChosen:           (id) => page._scrollTo(id)
                }
                ParamNote {
                    readonly property var _wait: stagedFacts.view("COM_FAIL_ACT_T")
                    // PX4 takes less than 0.1 s for no wait
                    visible:    page.sectionIdFilter === "" && !!_wait && _wait.rawValue > 0.1
                    text:       visible ? qsTr("Before it returns or lands, the vehicle holds for %1, so that the pilot can take over (COM_FAIL_ACT_T)").arg(page._amount("COM_FAIL_ACT_T")) : ""
                }

                // ---- battery
                Section {
                    sectionId: "Low Battery Failsafe"

                    Choice {
                        label:          page._t("Failsafe action")
                        fact:           stagedFacts.fact("COM_LOW_BAT_ACT")
                        names:          page._batteryActions
                        caution:        !page._batteryActs
                        description:    caution ? qsTr("The vehicle flies on until the battery is empty") : ""
                    }
                    Amount {
                        label:          page._t("Battery warn level")
                        fact:           stagedFacts.fact("BAT_LOW_THR")
                    }
                    Amount {
                        label:          page._t("Battery failsafe level")
                        fact:           stagedFacts.fact("BAT_CRIT_THR")
                    }
                    Amount {
                        label:          page._t("Battery emergency level")
                        fact:           stagedFacts.fact("BAT_EMERGEN_THR")
                    }
                    ParamNote {
                        objectName: "safetySetup_batteryOrder"
                        visible:    page._rawOf("BAT_LOW_THR") <= page._rawOf("BAT_CRIT_THR") || page._rawOf("BAT_CRIT_THR") <= page._rawOf("BAT_EMERGEN_THR")
                        warning:    true
                        text:       qsTr("The levels have to go down: first the warning, then the failsafe, then the emergency")
                    }
                }

                // ---- obstacles
                Section {
                    sectionId: "Object Detection"

                    LimitSwitch {
                        divider:        false
                        label:          page._t("Collision prevention minimum distance")
                        fact:           stagedFacts.fact("CP_DIST")
                        view:           page._distance
                        // 5 m and -1 are the values of upstream
                        switchOn:       () => { page._distance.rawValue = 5 }
                        switchOff:      () => { page._distance.rawValue = -1 }
                        description:    checked ? qsTr("Needs a distance sensor, and works in Position mode only") : qsTr("Off: the vehicle does not stop in front of an obstacle")
                    }
                    Amount {
                        secondary:      true
                        label:          qsTr("Distance")
                        fact:           stagedFacts.fact("CP_DIST")
                        visible:        fact !== null && page._distance.rawValue > 0
                    }
                    ParamSwitch {
                        Layout.fillWidth:   true
                        visible:            true
                        divider:            !!page._distance
                        custom:             true
                        label:              page._t("Show obstacle distance overlay")
                        description:        qsTr("A setting of this station: it applies at once")
                        checked:            !!page._overlay.rawValue
                        changed:            false
                        onToggled:          (checked) => { page._overlay.rawValue = checked }
                    }
                }

                // ---- radio
                Section {
                    sectionId: "RC/Joystick Loss Failsafe"

                    ParamNote {
                        visible:    page._noSticks
                        warning:    true
                        text:       qsTr("The vehicle listens to no sticks (COM_RC_IN_MODE is 4), so it does not notice that they are lost")
                    }
                    Choice {
                        label:          page._t("Failsafe action")
                        fact:           stagedFacts.fact("NAV_RCL_ACT")
                        names:          page._radioActions
                        description:    !!page._radio && page._radio.rawValue === 7 ? qsTr("No failsafe: in a mission and in the other automatic modes the vehicle flies on")
                                                                                    : page._consequence(page._radio, [5, 6], 0)
                        caution:        description !== ""
                    }
                    Amount {
                        label:          page._t("RC/joystick loss timeout")
                        fact:           stagedFacts.fact("COM_RC_LOSS_T")
                    }
                    ParamNote {
                        readonly property var _names: page._exceptions("COM_RCL_EXCEPT")
                        visible:    _names.length > 0 && !page._noSticks
                        warning:    true
                        text:       qsTr("Nothing happens in: %1 (%2)").arg(_names.join(", ")).arg("COM_RCL_EXCEPT")
                    }
                    ParamNote {
                        visible:    !page._noSticks
                        text:       qsTr("Armed without a radio or a joystick, the vehicle does not miss them")
                    }
                }

                // ---- this station
                Section {
                    sectionId: "Data Link Loss Failsafe"

                    Choice {
                        label:          page._t("Failsafe action")
                        fact:           stagedFacts.fact("NAV_DLL_ACT")
                        names:          page._linkActions
                        description:    page._consequence(page._station, [5, 6], 0)
                        caution:        description !== ""
                    }
                    Amount {
                        label:          page._t("Data link loss timeout")
                        fact:           stagedFacts.fact("COM_DL_LOSS_T")
                    }
                    ParamNote {
                        readonly property var _names: page._exceptions("COM_DLL_EXCEPT")
                        visible:    _names.length > 0 && !!page._station && page._station.rawValue !== 0
                        warning:    true
                        text:       qsTr("Nothing happens in: %1 (%2)").arg(_names.join(", ")).arg("COM_DLL_EXCEPT")
                    }
                }

                // ---- the way home and the fence, drawn
                ReturnSketch {
                    readonly property string sectionId: ""
                    objectName:             "safetySetup_sketch"
                    Layout.fillWidth:       true
                    Layout.topMargin:       page._gap
                    visible:                page._shown("Geofence Failsafe") || page._shown("Return to launch settings")
                    returnAltitude:         page._rawOf("RTL_RETURN_ALT") || 0
                    returnText:             qsTr("Returns at %1").arg(page._amount("RTL_RETURN_ALT"))
                    returnStaged:           page._staged("RTL_RETURN_ALT")
                    lands:                  !page._delay || page._delay.rawValue >= 0
                    homeStaged:             page._staged("RTL_LAND_DELAY") || page._staged("MPC_LAND_SPEED") || page._staged(_homeHeight)
                    /// It never climbs for the waiting: the lower of the two (rtl_direct.cpp)
                    readonly property string _homeHeight: page._rawOf("RTL_DESCEND_ALT") > page._rawOf("RTL_RETURN_ALT") ? "RTL_RETURN_ALT" : "RTL_DESCEND_ALT"
                    homeText: {
                        const wait = page._delay ? page._delay.rawValue : 0, height = page._amount(_homeHeight)
                        if (wait < 0) {
                            return qsTr("Comes down to %1 and stays there").arg(height)
                        }
                        const landing = page._hovers && stagedFacts.fact("MPC_LAND_SPEED") ? qsTr("Lands at %1").arg(page._amount("MPC_LAND_SPEED")) : qsTr("Then lands")
                        return wait > 0 ? qsTr("Waits %1 at %2").arg(page._amount("RTL_LAND_DELAY")).arg(height) + "\n" + landing
                                        : page._hovers ? landing : qsTr("Comes down to %1").arg(height) + "\n" + landing
                    }
                    ceiling:                page._ceilingOn ? page._ceiling.rawValue : NaN
                    ceilingText:            qsTr("Fence %1").arg(page._amount("GF_MAX_VER_DIST"))
                    ceilingStaged:          page._staged("GF_MAX_VER_DIST")
                    radiusText:             page._radiusOn ? qsTr("Radius %1").arg(page._amount("GF_MAX_HOR_DIST")) : ""
                    radiusStaged:           page._staged("GF_MAX_HOR_DIST")
                }
                ParamNote {
                    objectName: "safetySetup_overFence"
                    visible:    page._overFence && (page._shown("Geofence Failsafe") || page._shown("Return to launch settings"))
                    warning:    true
                    text:       qsTr("The fence is lower than the return altitude: on the way home the vehicle would break it")
                }

                // ---- fence
                Section {
                    sectionId: "Geofence Failsafe"

                    Choice {
                        label:          page._t("Action on breach")
                        fact:           stagedFacts.fact("GF_ACTION")
                        names:          page._fenceActions
                        description:    page._consequence(page._fence, [4], 1)
                        caution:        description !== ""
                    }
                    LimitSwitch {
                        label:          page._t("Max radius")
                        fact:           stagedFacts.fact("GF_MAX_HOR_DIST")
                        view:           page._radius
                        switchOn:       () => { page._radius.value = 100 }
                        switchOff:      () => { page._radius.value = 0 }
                        description:    checked ? "" : qsTr("Off: no limit around home")
                    }
                    Amount {
                        secondary:      true
                        label:          qsTr("Distance from home")
                        fact:           stagedFacts.fact("GF_MAX_HOR_DIST")
                        visible:        fact !== null && page._radiusOn
                    }
                    LimitSwitch {
                        label:          page._t("Max altitude")
                        fact:           stagedFacts.fact("GF_MAX_VER_DIST")
                        view:           page._ceiling
                        switchOn:       () => { page._ceiling.value = 100 }
                        switchOff:      () => { page._ceiling.value = 0 }
                        description:    checked ? "" : qsTr("Off: no limit above home")
                    }
                    Amount {
                        secondary:      true
                        label:          qsTr("Height above home")
                        fact:           stagedFacts.fact("GF_MAX_VER_DIST")
                        visible:        fact !== null && page._ceilingOn
                    }
                    ParamNote {
                        text:       qsTr("The action is the same for the fence that is drawn in the plan")
                    }
                }

                // ---- return
                Section {
                    sectionId: "Return to launch settings"

                    Amount {
                        label:          page._t("Climb to altitude of")
                        fact:           stagedFacts.fact("RTL_RETURN_ALT")
                        description:    (page._rawOf("RTL_CONE_ANG") > 0 ? qsTr("Close to home it climbs less") + ". " : "") + qsTr("If it flies higher, it does not come down for the way")
                    }
                    ParamOptions {
                        Layout.fillWidth:   true
                        label:              page._t("Return to launch, then:")
                        fact:               stagedFacts.fact("RTL_LAND_DELAY")
                        raw:                true
                        options: {
                            const now = page._delay ? page._delay.rawValue : 0
                            return [
                                { text: page._t("Land immediately"), value: 0, on: now === 0 },
                                { text: page._t("Loiter and do not land"), value: -1, on: now < 0 },
                                // Chosen again it keeps the time that is there
                                { text: page._t("Loiter and land after specified time"), value: now > 0 ? now : 60, on: now > 0 }
                            ]
                        }
                    }
                    Amount {
                        secondary:      true
                        label:          page._t("Loiter time")
                        fact:           stagedFacts.fact("RTL_LAND_DELAY")
                        visible:        fact !== null && page._delay.rawValue > 0
                    }
                    Amount {
                        label:          page._t("Loiter altitude")
                        fact:           stagedFacts.fact("RTL_DESCEND_ALT")
                        // Wings circle down to this height also when they land at once
                        visible:        fact !== null && (!page._hovers || !!page._delay && page._delay.rawValue !== 0)
                    }
                }

                // ---- landing
                Section {
                    sectionId: "Land Mode Settings"

                    Amount {
                        label:          page._t("Landing descent rate")
                        fact:           stagedFacts.fact("MPC_LAND_SPEED")
                    }
                    LimitSwitch {
                        divider:        stagedFacts.fact("MPC_LAND_SPEED") !== null
                        label:          qsTr("Disarm after landing")
                        fact:           stagedFacts.fact("COM_DISARM_LAND")
                        view:           page._disarm
                        switchOn:       () => { page._disarm.value = 2 }
                        switchOff:      () => { page._disarm.value = 0 }
                        caution:        !checked
                        description:    checked ? "" : qsTr("Off: on the ground the motors turn until the pilot disarms")
                    }
                    Amount {
                        secondary:      true
                        label:          page._t("Disarm after")
                        fact:           stagedFacts.fact("COM_DISARM_LAND")
                        visible:        fact !== null && page._disarm.rawValue > 0
                    }
                }
            }
        }
    }
}
