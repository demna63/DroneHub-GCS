import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

import Custom

/// ArduPilot failsafes: first one list of what the vehicle does in each case, then the rows that set it up. Upstream generates this
/// file from VehicleConfig/APMFailsafes.VehicleConfig.json; the section names come from there, so the sidebar and the page say the same.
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

            readonly property string _json:     "APMFailsafes.VehicleConfig.json"
            readonly property var    _stage:    QGroundControl.corePlugin.stagedParameters
            readonly property bool   _copter:   controller.vehicle.multiRotor
            readonly property bool   _plane:    controller.vehicle.fixedWing
            readonly property bool   _rover:    controller.parameterExists(-1, "MODE1")
            readonly property real   _gap:      Math.round(ScreenTools.defaultFontPixelHeight * 1.1)

            readonly property var _options:     stagedFacts.view("FS_OPTIONS")
            readonly property var _throttle:    stagedFacts.view("FS_THR_ENABLE")
            readonly property var _station:     stagedFacts.view(_plane ? "FS_GCS_ENABL" : "FS_GCS_ENABLE")
            readonly property var _planeRadio:  stagedFacts.view("THR_FAILSAFE")
            readonly property bool _throttleOn: _isOn(_throttle)
            readonly property bool _stationOn:  _isOn(_station)
            readonly property bool _planeRadioOn: !!_planeRadio && _planeRadio.value === 1

            /// [{ id, prefix, number }] of the batteries that the vehicle has parameters for
            readonly property var _batteries: {
                const found = []
                for (let i = 0; i < 16; i++) {
                    const name = i <= 8 ? String(i + 1) : String.fromCharCode(65 + i - 9)
                    const prefix = i === 0 ? "BATT_" : `BATT${name}_`
                    if (!controller.parameterExists(-1, prefix + "MONITOR")) {
                        break
                    }
                    found.push({ name: name, prefix: prefix })
                }
                // The names of VehicleComponent::sectionIds()
                return found.map(battery => Object.assign(battery, { id: found.length > 1 ? "Battery Failsafe " + battery.name : "Battery Failsafe",
                                                                     number: found.length > 1 ? " " + battery.name : "" }))
            }

            // ---- the actions that the page offers, as value and name
            readonly property var _returnActions: [[1, _t("RTL")], [5, _t("Land")], [3, _t("SmartRTL or RTL")], [4, _t("SmartRTL or Land")],
                                                   [6, _t("Auto DO_LAND_START or RTL")], [7, _t("Brake or Land")]]
            readonly property var _throttleActions: [[1, _t("Always RTL")], [3, _t("Always Land")], [4, _t("Always SmartRTL or RTL")],
                                                     [5, _t("Always SmartRTL or Land")], [6, _t("Auto DO_LAND_START or RTL")], [7, _t("Always Brake or Land")]]
            readonly property var _ekfActions: _rover ? [[1, _t("Hold")], [2, _t("Report only")]]
                                                      : [[1, _t("Land if position required")], [2, _t("AltHold if position required")], [3, _t("Land from all modes")]]
            readonly property var _reckoningActions: [[1, _t("Land")], [2, _t("RTL")], [3, _t("SmartRTL or RTL")], [4, _t("SmartRTL or Land")], [6, _t("Auto Land/Return or RTL")]]
            readonly property var _roverActions: [[0, _t("Nothing")], [1, _t("RTL")], [2, _t("Hold")], [3, _t("SmartRTL or RTL")], [4, _t("SmartRTL or Hold")],
                                                  [5, _t("Terminate")], [6, _t("Loiter or Hold")]]
            readonly property var _planeTriggers: [[1, _t("Heartbeat")], [2, _t("Heartbeat and Remote RSSI")], [3, _t("Heartbeat and AUTO")]]
            readonly property var _crashActions: [[1, _t("Hold")], [2, _t("Hold and Disarm")]]

            // ---- the cases where a failsafe of ArduCopter does not come (FS_OPTIONS)
            readonly property var _radioExceptions: [{ text: _t("In Auto mode"), bit: 1 }, { text: _t("In Guided mode"), bit: 4 }, { text: _t("Landing"), bit: 8, when: qsTr("while landing") }]
            readonly property var _stationExceptions: [{ text: _t("In Auto mode"), bit: 2 }, { text: _t("In pilot control"), bit: 16 }, { text: _t("Landing"), bit: 8, when: qsTr("while landing") }]
            /// For the battery. The EKF and dead reckoning failsafes do not read FS_OPTIONS: they interrupt a landing, too
            readonly property var _landingException: [{ text: _t("Landing"), bit: 8, when: qsTr("while landing") }]

            function _t(text) { return qsTranslate("APMFailsafes.VehicleConfig.json", text) }
            function _isOn(view) { return !!view && view.rawValue !== 0 }

            function sectionVisible(sectionId) {
                switch (sectionId) {
                case "Ground Station Failsafe":     return _copter || _plane || _rover
                case "Failsafe Triggers":           return _plane
                case "RC Failsafe":                 return _copter
                case "Throttle Failsafe":
                case "EKF Failsafe":
                case "Other Failsafe Options":      return _copter || _rover
                case "Dead Reckoning Failsafe":     return _copter && controller.parameterExists(-1, "FS_DR_ENABLE")
                default:                            return true
                }
            }
            function _shown(sectionId) { return sectionVisible(sectionId) && (sectionIdFilter === "" || sectionIdFilter === sectionId) }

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

            // ---- texts of the list. A change that waits counts, so the list says what the vehicle will do once it is written
            function _staged(name) {
                const fact = stagedFacts.fact(name)
                return void(_stage.revision), !!fact && _stage.contains(fact)
            }
            function _amount(name) {
                const fact = stagedFacts.fact(name)
                if (!fact) {
                    return ""
                }
                const text = (void(_stage.revision), void(fact.value), _stage.numberText(fact, _stage.value(fact)))
                return fact.units ? `${text} ${fact.units}` : text
            }
            function _positive(name) {
                const view = stagedFacts.view(name)
                return !!view && view.value > 0
            }
            function _actionName(actions, value) {
                const action = actions.find(one => one[0] === value)
                // 2 of older firmware (go on with the mission): ArduCopter returns with it now
                return action ? action[1] : value === 2 && (actions === _throttleActions || actions === _returnActions) ? _t("RTL") + " (2)" : String(value)
            }
            /// Name that the parameter's own list gives the value
            function _choiceName(name) {
                const fact = stagedFacts.fact(name)
                const view = stagedFacts.view(name)
                if (!fact) {
                    return ""
                }
                const index = Array.from(fact.enumValues).findIndex(value => Number(value) === view.value)
                return index < 0 ? String(view.value) : _t(fact.enumStrings[index])
            }
            function _except(exceptions) {
                const names = _options ? exceptions.filter(one => (_options.value & one.bit) !== 0).map(one => one.when || one.text) : []
                return names.length > 0 ? qsTr("Except: %1").arg(names.join(", ")) : ""
            }
            /// One of these flags waits to be written; the others of the parameter belong to other failsafes
            function _flagsStaged(exceptions) {
                return !!_options && exceptions.some(one => stagedFacts.differs(() => (_options.value & one.bit) !== 0))
            }
            /// Without this time the vehicle does not look at the voltage
            function _watchesVoltage(battery) { return !stagedFacts.fact(battery.prefix + "LOW_TIMER") || _positive(battery.prefix + "LOW_TIMER") }
            /// 3 measures the voltage alone, so the used mAh stay unknown
            function _countsCurrent(battery) { return stagedFacts.view(battery.prefix + "MONITOR")?.rawValue !== 3 }
            function _batteryRow(battery, critical) {
                const level = critical ? "CRT" : "LOW"
                const action = battery.prefix + `FS_${level}_ACT`
                const limits = [_watchesVoltage(battery) ? "VOLT" : "", _countsCurrent(battery) ? "MAH" : ""].filter(kind => kind !== "")
                                    .map(kind => `${battery.prefix}${level}_${kind}`).filter(name => _positive(name))
                const warnsOnly = !_isOn(stagedFacts.view(action))
                return {
                    id:         battery.id,
                    event:      (critical ? qsTr("Battery critical") : qsTr("Battery low")) + battery.number,
                    when:       limits.length > 0 ? qsTr("Below %1").arg(limits.map(name => _amount(name)).join(", ")) : "",
                    action:     limits.length === 0 ? qsTr("Never noticed: no threshold") : warnsOnly ? qsTr("Only a warning") : _choiceName(action),
                    warning:    limits.length === 0 || warnsOnly,
                    staged:     _staged(action) || _staged(`${battery.prefix}${level}_VOLT`) || _staged(`${battery.prefix}${level}_MAH`) || _copter && !warnsOnly && _flagsStaged(_landingException),
                    except:     _copter && limits.length > 0 && !warnsOnly ? _except(_landingException) : ""
                }
            }
            readonly property var _rows: {
                const rows = []
                const add = (id, event, on, when, action, staged, except) =>
                    rows.push({ id: id, event: event, when: when, action: on ? action : qsTr("Does nothing"), warning: !on, staged: staged, except: on ? except || "" : "" })
                const signal = name => qsTr("No signal, or throttle below %1").arg(_amount(name))
                const silence = name => qsTr("No contact for %1").arg(_amount(name))

                if (_copter || _rover) {
                    const acts = _copter || _isOn(stagedFacts.view("FS_ACTION"))
                    const what = view => _copter ? _actionName(view === _throttle ? _throttleActions : _returnActions, view.rawValue)
                                                 : _actionName(_roverActions, stagedFacts.view("FS_ACTION").rawValue)
                    const except = (view, exceptions) => _copter ? _except(exceptions) : view && view.rawValue === 2 ? qsTr("Except: %1").arg(_t("In Auto mode")) : ""
                    if (_throttle) {
                        add("Throttle Failsafe", qsTr("Radio lost"), _throttleOn && acts, signal("FS_THR_VALUE"), what(_throttle),
                            _staged("FS_THR_ENABLE") || _staged("FS_THR_VALUE") || _rover && _staged("FS_ACTION") || _copter && _flagsStaged(_radioExceptions),
                            except(_throttle, _radioExceptions))
                    }
                    if (_station) {
                        add("Ground Station Failsafe", qsTr("This station lost"), _stationOn && acts, silence("FS_GCS_TIMEOUT"), what(_station),
                            _staged("FS_GCS_ENABLE") || _staged("FS_GCS_TIMEOUT") || _rover && _staged("FS_ACTION") || _copter && _flagsStaged(_stationExceptions),
                            except(_station, _stationExceptions))
                    }
                }
                if (_plane) {
                    const long = qsTr("%1, after %2").arg(_choiceName("FS_LONG_ACTN")).arg(_amount("FS_LONG_TIMEOUT"))
                    const longStaged = _staged("FS_LONG_ACTN") || _staged("FS_LONG_TIMEOUT")
                    // 3: no short failsafe, 0: the long one only continues
                    const reacts = stagedFacts.view("FS_SHORT_ACTN")?.value !== 3 || _isOn(stagedFacts.view("FS_LONG_ACTN"))
                    add("Failsafe Triggers", qsTr("Radio lost"), _planeRadioOn && reacts, signal("THR_FS_VALUE"), _choiceName("FS_SHORT_ACTN"),
                        longStaged || _staged("THR_FAILSAFE") || _staged("THR_FS_VALUE") || _staged("FS_SHORT_ACTN"), qsTr("Then: %1").arg(long))
                    if (_station) {
                        add("Ground Station Failsafe", qsTr("This station lost"), _stationOn, _stationOn ? _actionName(_planeTriggers, _station.rawValue) : "", long,
                            longStaged || _staged("FS_GCS_ENABL"))
                    }
                }
                if (_batteries.length > 0 && !_isOn(stagedFacts.view("BATT_MONITOR"))) {
                    rows.push({ id: _batteries[0].id, event: qsTr("Battery low") + _batteries[0].number, when: "", action: qsTr("Never noticed: no monitor"), warning: true })
                }
                for (const battery of _batteries) {
                    if (_isOn(stagedFacts.view(battery.prefix + "MONITOR"))) {
                        rows.push(_batteryRow(battery, false), _batteryRow(battery, true))
                    }
                }
                const ekf = stagedFacts.view("FS_EKF_ACTION")
                if ((_copter || _rover) && ekf) {
                    const on = _isOn(ekf) && _positive("FS_EKF_THRESH")
                    add("EKF Failsafe", qsTr("Position unreliable"), on, qsTr("EKF variance above %1").arg(_amount("FS_EKF_THRESH")),
                        _actionName(_ekfActions, ekf.rawValue), _staged("FS_EKF_ACTION") || _staged("FS_EKF_THRESH"))
                    if (_copter && !_isOn(ekf) || _rover && ekf.rawValue === 2) {
                        Object.assign(rows[rows.length - 1], { action: _t("Report only"), warning: true })
                    }
                }
                const reckoning = stagedFacts.view("FS_DR_ENABLE")
                if (_copter && reckoning) {
                    add("Dead Reckoning Failsafe", qsTr("GPS lost, wind estimate left"), _isOn(reckoning), qsTr("At once, for up to %1 s").arg(_amount("FS_DR_TIMEOUT").replace(/ .*/, "")),
                        _actionName(_reckoningActions, reckoning.rawValue), _staged("FS_DR_ENABLE") || _staged("FS_DR_TIMEOUT"))
                }
                const crash = stagedFacts.view("FS_CRASH_CHECK")
                if ((_copter || _rover) && crash) {
                    add("Other Failsafe Options", qsTr("Crash"), _isOn(crash), "", _rover ? _actionName(_crashActions, crash.rawValue) : qsTr("Motors stop"), _staged("FS_CRASH_CHECK"))
                }
                return rows
            }

            /// Choice of an action: the switch above it names the parameter and shows what the vehicle still has
            component ActionChoice: ParamOptions {
                property var  actions: []
                property var  view: null
                Layout.fillWidth:   true
                secondary:          true
                raw:                true
                // A value that is not offered stays readable as long as the vehicle has it
                readonly property var _shownActions: !view || view.rawValue === 0 || actions.some(action => action[0] === view.rawValue)
                                                        ? actions : actions.concat([[view.rawValue, page._actionName(actions, view.rawValue)]])
                options:            _shownActions.map(action => ({ text: action[1], value: action[0], on: !!view && view.rawValue === action[0] }))
            }
            component Section: ParamSection {
                property string sectionId
                Layout.fillWidth: true
            }

            ColumnLayout {
                id:         column
                spacing:    0
                width:      configPage.pageWidth

                FailsafeBoard {
                    objectName:         "failsafesSetup_board"
                    Layout.fillWidth:   true
                    visible:            page.sectionIdFilter === ""
                    rows:               page._rows
                    onChosen:           (id) => page._scrollTo(id)
                }

                Repeater {
                    model: page._batteries

                    Section {
                        id: battery
                        required property var modelData
                        readonly property bool _measured:   page._isOn(stagedFacts.view(modelData.prefix + "MONITOR"))
                        function _fact(name)    { return stagedFacts.fact(modelData.prefix + name) }
                        function _warns(name)   { return !page._isOn(stagedFacts.view(modelData.prefix + name)) }

                        sectionId:  modelData.id
                        visible:    page._shown(sectionId) && (_measured || modelData.prefix === "BATT_")
                        heading:    page._t("Battery Failsafe") + modelData.number

                        ParamNote {
                            visible:    !battery._measured
                            warning:    true
                            text:       qsTr("The vehicle does not measure this battery (BATT_MONITOR is 0), so it cannot react to it")
                        }
                        ParamChoice {
                            Layout.fillWidth:   true
                            label:              page._t("Low action")
                            fact:               battery._measured ? battery._fact("FS_LOW_ACT") : null
                            caution:            battery._warns("FS_LOW_ACT")
                            description:        caution ? qsTr("The vehicle only warns and flies on") : ""
                        }
                        ParamNumber {
                            Layout.fillWidth:   true
                            label:              page._t("Low voltage threshold")
                            fact:               battery._measured ? battery._fact("LOW_VOLT") : null
                            caution:            Number(value) > 0 && !page._watchesVoltage(battery.modelData)
                            description:        caution ? qsTr("Does not work: %1LOW_TIMER is 0").arg(battery.modelData.prefix) : Number(value) > 0 ? "" : qsTr("0: not used")
                        }
                        ParamNumber {
                            Layout.fillWidth:   true
                            label:              page._t("Low mAh threshold")
                            fact:               battery._measured ? battery._fact("LOW_MAH") : null
                            caution:            Number(value) > 0 && !page._countsCurrent(battery.modelData)
                            description:        caution ? qsTr("Does not work: this monitor does not measure the current") : Number(value) > 0 ? qsTr("Capacity that is left") : qsTr("0: not used")
                        }
                        ParamChoice {
                            Layout.fillWidth:   true
                            divider:            true
                            label:              page._t("Critical action")
                            fact:               battery._measured ? battery._fact("FS_CRT_ACT") : null
                            caution:            battery._warns("FS_CRT_ACT")
                            description:        caution ? qsTr("The vehicle only warns and flies on") : ""
                        }
                        ParamNumber {
                            Layout.fillWidth:   true
                            label:              page._t("Critical voltage threshold")
                            fact:               battery._measured ? battery._fact("CRT_VOLT") : null
                            caution:            Number(value) > 0 && !page._watchesVoltage(battery.modelData)
                            description:        caution ? qsTr("Does not work: %1LOW_TIMER is 0").arg(battery.modelData.prefix) : Number(value) > 0 ? "" : qsTr("0: not used")
                        }
                        ParamNumber {
                            Layout.fillWidth:   true
                            label:              page._t("Critical mAh threshold")
                            fact:               battery._measured ? battery._fact("CRT_MAH") : null
                            caution:            Number(value) > 0 && !page._countsCurrent(battery.modelData)
                            description:        caution ? qsTr("Does not work: this monitor does not measure the current") : Number(value) > 0 ? qsTr("Capacity that is left") : qsTr("0: not used")
                        }
                        ParamFlags {
                            Layout.fillWidth:   true
                            label:              page._t("Ignore failsafe if:")
                            description:        qsTr("FS_OPTIONS. Landing counts for the radio, this station and the battery")
                            fact:               page._copter && battery._measured ? stagedFacts.fact("FS_OPTIONS") : null
                            entries:            page._landingException
                        }
                    }
                }

                // ---- this station
                Section {
                    sectionId:          "Ground Station Failsafe"
                    visible:            page._shown(sectionId)
                    Layout.topMargin:   page._gap

                    FailsafeSwitch {
                        Layout.fillWidth:   true
                        label:              page._t("Ground Station Failsafe")
                        facts:              stagedFacts
                        param:              page._plane ? "FS_GCS_ENABL" : "FS_GCS_ENABLE"
                        onText:             qsTr("The vehicle stops hearing this station")
                        offText:            qsTr("Off: the vehicle does not react when it stops hearing this station")
                    }
                    ActionChoice {
                        label:      page._t("Trigger:")
                        fact:       stagedFacts.fact("FS_GCS_ENABL")
                        view:       page._station
                        actions:    page._planeTriggers
                        visible:    page._plane && page._stationOn
                    }
                    ActionChoice {
                        label:      page._t("Action:")
                        fact:       stagedFacts.fact("FS_GCS_ENABLE")
                        view:       page._station
                        actions:    page._returnActions
                        visible:    page._copter && page._stationOn
                    }
                    ActionChoice {
                        label:          page._t("Action:")
                        secondary:      false
                        fact:           stagedFacts.fact("FS_ACTION")
                        view:           stagedFacts.view("FS_ACTION")
                        actions:        page._roverActions
                        visible:        page._rover && page._stationOn
                        caution:        value === 0
                        description:    qsTr("The same for a lost radio")
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        label:              page._t("Timeout")
                        fact:               stagedFacts.fact("FS_GCS_TIMEOUT")
                        visible:            fact !== null && !page._plane && page._stationOn
                    }
                    ParamFlags {
                        Layout.fillWidth:   true
                        label:              page._t("Ignore failsafe if:")
                        description:        qsTr("FS_OPTIONS. Landing counts for the radio, this station and the battery")
                        fact:               stagedFacts.fact("FS_OPTIONS")
                        entries:            page._stationExceptions
                        visible:            !!fact && page._copter && page._stationOn
                    }
                    RoverExceptions {
                        visible:    page._rover && page._stationOn
                        facts:      stagedFacts
                        param:      "FS_GCS_ENABLE"
                    }
                }

                // ---- plane: radio and transition
                Section {
                    sectionId:  "Failsafe Triggers"
                    visible:    page._shown(sectionId)
                    heading:    page._t("Failsafe Triggers")

                    ParamSwitch {
                        Layout.fillWidth:   true
                        label:              page._t("Throttle PWM threshold")
                        fact:               stagedFacts.fact("THR_FAILSAFE")
                        custom:             true
                        checked:            page._planeRadioOn
                        changed:            stagedFacts.differs(() => !!page._planeRadio && page._planeRadio.value === 1)
                        caution:            !checked
                        description:        checked ? qsTr("The radio is lost: no signal, or throttle below the threshold")
                                                    : Number(value) === 2 ? qsTr("2: a lost radio is noticed, but no action follows")
                                                                          : qsTr("Off: the vehicle does not react to a lost radio")
                        onToggled:          (checked) => stagedFacts.toggle("THR_FAILSAFE = 0", checked, () => page._planeRadio.value === 1,
                                                                            () => { page._planeRadio.value = 1 }, () => { page._planeRadio.value = 0 })
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        label:              page._t("PWM threshold")
                        fact:               stagedFacts.fact("THR_FS_VALUE")
                        visible:            fact !== null && page._planeRadioOn
                    }
                    ParamChoice {
                        Layout.fillWidth:   true
                        divider:            true
                        label:              page._t("Short failsafe action")
                        fact:               stagedFacts.fact("FS_SHORT_ACTN")
                        description:        qsTr("As soon as the radio is lost")
                    }
                    ParamChoice {
                        Layout.fillWidth:   true
                        label:              page._t("Long failsafe action")
                        fact:               stagedFacts.fact("FS_LONG_ACTN")
                        description:        qsTr("When the radio or this station does not come back")
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        label:              page._t("Long failsafe timeout")
                        fact:               stagedFacts.fact("FS_LONG_TIMEOUT")
                    }
                    ParamChoice {
                        Layout.fillWidth:   true
                        divider:            true
                        label:              page._t("VTOL transition failure action")
                        fact:               stagedFacts.fact("Q_TRANS_FAIL_ACT")
                        visible:            fact !== null && controller.parameterExists(-1, "Q_TRANS_FAIL")
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        label:              page._t("VTOL transition failure timeout")
                        fact:               stagedFacts.fact("Q_TRANS_FAIL")
                        caution:            Number(value) === 0
                        description:        caution ? qsTr("0: no limit, so the action never comes") : ""
                    }
                }

                // ---- radio
                Section {
                    sectionId:  "RC Failsafe"
                    visible:    page._shown(sectionId)
                    heading:    page._t("RC Failsafe")

                    ParamNote {
                        warning:    !page._throttleOn
                        text:       page._throttleOn ? qsTr("A lost signal starts the action of the throttle failsafe: %1").arg(page._actionName(page._throttleActions, page._throttle.rawValue))
                                                     : qsTr("The vehicle does not react to a lost signal either while the throttle failsafe is off (FS_THR_ENABLE)")
                    }
                    ParamFlags {
                        Layout.fillWidth:   true
                        label:              page._t("Ignore failsafe if:")
                        description:        qsTr("FS_OPTIONS. Landing counts for the radio, this station and the battery")
                        fact:               stagedFacts.fact("FS_OPTIONS")
                        entries:            page._radioExceptions
                    }
                }
                Section {
                    sectionId:          "Throttle Failsafe"
                    visible:            page._shown(sectionId)
                    Layout.topMargin:   page._gap

                    FailsafeSwitch {
                        Layout.fillWidth:   true
                        label:              page._t("Throttle Failsafe")
                        facts:              stagedFacts
                        param:              "FS_THR_ENABLE"
                        onText:             qsTr("The radio is lost: no signal, or throttle below the threshold")
                        offText:            qsTr("Off: the vehicle does not react to a lost radio")
                    }
                    ActionChoice {
                        label:      page._t("Action:")
                        fact:       stagedFacts.fact("FS_THR_ENABLE")
                        view:       page._throttle
                        actions:    page._throttleActions
                        visible:    page._copter && page._throttleOn
                    }
                    ActionChoice {
                        label:          page._t("Action:")
                        secondary:      false
                        fact:           stagedFacts.fact("FS_ACTION")
                        view:           stagedFacts.view("FS_ACTION")
                        actions:        page._roverActions
                        visible:        page._rover && page._throttleOn
                        caution:        value === 0
                        description:    qsTr("The same for a lost station")
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        label:              page._t("PWM threshold")
                        fact:               stagedFacts.fact("FS_THR_VALUE")
                        visible:            fact !== null && page._throttleOn
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        label:              page._t("Timeout")
                        fact:               page._rover ? stagedFacts.fact("FS_TIMEOUT") : null
                        visible:            fact !== null && page._throttleOn
                    }
                    ParamFlags {
                        Layout.fillWidth:   true
                        label:              page._t("Ignore failsafe if:")
                        description:        qsTr("FS_OPTIONS. Landing counts for the radio, this station and the battery")
                        fact:               stagedFacts.fact("FS_OPTIONS")
                        entries:            page._radioExceptions
                        // On the whole page the same flags stand right above, with the lost signal
                        visible:            !!fact && page._copter && page._throttleOn && page.sectionIdFilter !== ""
                    }
                    RoverExceptions {
                        visible:    page._rover && page._throttleOn
                        facts:      stagedFacts
                        param:      "FS_THR_ENABLE"
                    }
                }

                // ---- position
                Section {
                    sectionId:          "EKF Failsafe"
                    visible:            page._shown(sectionId)
                    Layout.topMargin:   page._gap

                    FailsafeSwitch {
                        id:                 ekfSwitch
                        Layout.fillWidth:   true
                        label:              page._t("EKF Failsafe")
                        facts:              stagedFacts
                        param:              "FS_EKF_ACTION"
                        onText:             qsTr("The position estimate is not reliable: bad GPS or compass")
                        offText:            page._rover ? qsTr("Off: the vehicle does not react to an unreliable position")
                                                        : qsTr("Off: the vehicle only reports an unreliable position")
                    }
                    ActionChoice {
                        label:      page._t("Action:")
                        fact:       stagedFacts.fact("FS_EKF_ACTION")
                        view:       stagedFacts.view("FS_EKF_ACTION")
                        actions:    page._ekfActions
                        visible:    ekfSwitch.checked
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        label:              page._t("Threshold")
                        fact:               stagedFacts.fact("FS_EKF_THRESH")
                        visible:            fact !== null && ekfSwitch.checked
                        caution:            Number(value) === 0
                        description:        caution ? qsTr("0: the check is off, so the action never comes") : qsTr("0.6 strict, 0.8 usual, 1.0 relaxed")
                    }
                }
                Section {
                    sectionId:          "Dead Reckoning Failsafe"
                    visible:            page._shown(sectionId)
                    Layout.topMargin:   page._gap

                    FailsafeSwitch {
                        id:                 reckoningSwitch
                        Layout.fillWidth:   true
                        label:              page._t("Dead Reckoning Failsafe")
                        facts:              stagedFacts
                        param:              "FS_DR_ENABLE"
                        onText:             qsTr("The position source is gone and the vehicle navigates by its wind estimate alone")
                        offText:            qsTr("Off: the vehicle does not react until the EKF failsafe")
                    }
                    ActionChoice {
                        label:      page._t("Action:")
                        fact:       stagedFacts.fact("FS_DR_ENABLE")
                        view:       stagedFacts.view("FS_DR_ENABLE")
                        actions:    page._reckoningActions
                        visible:    reckoningSwitch.checked
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        label:              page._t("Timeout")
                        fact:               stagedFacts.fact("FS_DR_TIMEOUT")
                        visible:            fact !== null && reckoningSwitch.checked
                        description:        qsTr("After that the EKF failsafe starts")
                    }
                }

                // ---- the rest
                Section {
                    sectionId:  "Other Failsafe Options"
                    visible:    page._shown(sectionId)
                    heading:    page._t("Other Failsafe Options")

                    ParamSwitch {
                        Layout.fillWidth:   true
                        label:              page._t("Crash check failsafe")
                        fact:               page._copter ? stagedFacts.fact("FS_CRASH_CHECK") : null
                        caution:            !checked
                        description:        checked ? qsTr("Motors stop after a crash") : qsTr("Off: the motors keep turning after a crash")
                    }
                    FailsafeSwitch {
                        id:                 crashSwitch
                        Layout.fillWidth:   true
                        heading:            false
                        visible:            fact !== null && page._rover
                        label:              page._t("Crash check failsafe")
                        facts:              stagedFacts
                        param:              "FS_CRASH_CHECK"
                        offText:            qsTr("Off: the motors keep turning after a crash")
                    }
                    ActionChoice {
                        label:      page._t("Action:")
                        fact:       stagedFacts.fact("FS_CRASH_CHECK")
                        view:       stagedFacts.view("FS_CRASH_CHECK")
                        actions:    page._crashActions
                        visible:    page._rover && crashSwitch.checked
                    }
                    ParamSwitch {
                        Layout.fillWidth:   true
                        divider:            true
                        label:              page._t("Vibration failsafe")
                        fact:               page._copter ? stagedFacts.fact("FS_VIBE_ENABLE") : null
                        caution:            !checked
                        description:        checked ? qsTr("Strong vibration: altitude is held in another way") : qsTr("Off: strong vibration can spoil the altitude")
                    }
                    ParamSwitch {
                        Layout.fillWidth:   true
                        divider:            true
                        label:              page._t("Release gripper on any failsafe")
                        fact:               page._copter ? stagedFacts.fact("FS_OPTIONS") : null
                        bitMask:            32
                    }
                }
            }
        }
    }

    /// Rover: the value 2 of the switch itself means "not in Auto"
    component RoverExceptions: ColumnLayout {
        id: exceptions
        required property var       facts
        required property string    param
        readonly property var       _view: facts.view(param)
        function _ignoresAuto() { return !!_view && _view.rawValue === 2 }

        Layout.fillWidth:   true
        spacing:            0

        ParamNote { text: qsTranslate("APMFailsafes.VehicleConfig.json", "Ignore failsafe if:") }
        ParamSwitch {
            Layout.fillWidth:   true
            Layout.leftMargin:  ScreenTools.defaultFontPixelWidth * 2
            label:              qsTranslate("APMFailsafes.VehicleConfig.json", "In Auto mode")
            visible:            true
            custom:             true
            checked:            exceptions._ignoresAuto()
            changed:            exceptions.facts.differs(exceptions._ignoresAuto)
            onToggled:          (checked) => exceptions.facts.toggle(exceptions.param + " = 1", checked, exceptions._ignoresAuto,
                                                                     () => { exceptions._view.rawValue = 2 }, () => { exceptions._view.rawValue = 1 })
        }
        ParamSwitch {
            Layout.fillWidth:   true
            // Upstream says "Ignore failsafe if: in Hold mode", but in ArduRover the bit means that it comes in Hold, too
            label:              qsTr("Also in Hold mode")
            description:        checked ? "" : qsTr("Off: no failsafe while the vehicle stands in Hold")
            fact:               exceptions.facts.fact("FS_OPTIONS")
            bitMask:            1
        }
    }
}
