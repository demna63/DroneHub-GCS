import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

import Custom

/// ArduPilot airspeed: the speeds of the plane on one scale with the airspeed now, the sensors, and what watches them.
/// The sensor types are those of AP_Airspeed.h (4.5 and later): QGroundControl has other numbers for some of them.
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

            /// A copter or a rover only shows and logs the airspeed
            readonly property bool _plane:      controller.vehicle.fixedWing || controller.vehicle.vtol
            readonly property int  _first:      _type("ARSPD_")
            readonly property int  _second:     _type("ARSPD2_")
            readonly property bool _any:        _first !== 0 || _second !== 0

            function _raw(name) { return stagedFacts.view(name)?.rawValue ?? 0 }
            function _type(prefix) { return _raw(prefix + "TYPE") }
            /// A pressure sensor with a tube: not water speed (13), MSP (14) or an external AHRS (16)
            function _pitot(type) { return ![0, 13, 14, 16].includes(type) }
            function _onBus(type) { return [1, 3, 4, 5, 6, 7, 9, 10, 11, 12, 15, 17, 18, 19].includes(type) }

            // ---- speeds
            readonly property var  _stall:      stagedFacts.fact("AIRSPEED_STALL")
            readonly property var  _min:        stagedFacts.fact("AIRSPEED_MIN")
            readonly property var  _cruise:     stagedFacts.fact("AIRSPEED_CRUISE")
            readonly property var  _max:        stagedFacts.fact("AIRSPEED_MAX")
            readonly property bool _speeds:     _plane && !!_min && !!_cruise && !!_max
            readonly property real _vStall:     _stall ? stagedFacts.view("AIRSPEED_STALL").value : 0
            readonly property real _vMin:       _speeds ? stagedFacts.view("AIRSPEED_MIN").value : 0
            readonly property real _vCruise:    _speeds ? stagedFacts.view("AIRSPEED_CRUISE").value : 0
            readonly property real _vMax:       _speeds ? stagedFacts.view("AIRSPEED_MAX").value : 0
            // Read once: the array must stay the same while a handle is dragged
            readonly property var  _handles: !_speeds ? [] : [
                { fact: _stall,     label: qsTr("Stall"),   factor: 1, step: 1, zone: Qt.alpha(Theme.danger, 0.55) },
                { fact: _min,       label: qsTr("Minimum"), factor: 1, step: 1, zone: Qt.alpha(Theme.warning, 0.55) },
                { fact: _cruise,    label: qsTr("Cruise"),  factor: 1, step: 1, zone: Theme.meterTrack },
                { fact: _max,       label: qsTr("Maximum"), factor: 1, step: 1, zone: Theme.meterTrack }
            ].filter(handle => handle.fact)
            readonly property var  _nowFact:    controller.vehicle.airSpeed
            readonly property bool _measured:   _any && !!_nowFact && !isNaN(_nowFact.value)
            readonly property string _speedProblem: {
                if (!_speeds) {
                    return ""
                }
                if (_vCruise < _vMin || _vCruise > _vMax) {
                    return qsTr("The cruise speed is outside the minimum and the maximum")
                }
                if (_vStall > 0 && _vMin < _vStall) {
                    return qsTr("The minimum is below the stall speed: the plane may fall")
                }
                if (_vStall > 0 && _vMin < _vStall * 1.2 - 0.05) {
                    return qsTr("The minimum is too close to the stall speed: ArduPilot advises 20 % above it")
                }
                return _vMax < _vMin * 1.5 - 0.05 ? qsTr("The maximum is too close to the minimum: ArduPilot advises at least 50 % above it, or the height will not hold well") : ""
            }

            // ---- what watches the sensor in flight (AP_Airspeed_Health.cpp)
            readonly property int  _options:    _raw("ARSPD_OPTIONS")
            readonly property bool _byGround:   _raw("ARSPD_WIND_MAX") > 0
            readonly property bool _byEkf:      (_options & 8) !== 0 && _raw("ARSPD_WIND_GATE") > 0
            readonly property bool _watched:    _byGround || _byEkf

            /// One sensor: what it is, whether it is used, and its calibration
            component SensorSection: ParamSection {
                id: sensor
                property string prefix
                readonly property int  type:    page._type(prefix)
                readonly property bool pitot:   page._pitot(type)
                readonly property var  use:     stagedFacts.view(prefix + "USE")
                readonly property var  skip:    stagedFacts.view(prefix + "SKIP_CAL")
                Layout.fillWidth:   true
                visible:            stagedFacts.fact(prefix + "TYPE") !== null

                ParamChoice {
                    Layout.fillWidth:   true
                    label:              qsTr("Sensor type")
                    fact:               stagedFacts.fact(sensor.prefix + "TYPE")
                    description:        staged ? qsTr("Works after a reboot") : ""
                }
                ParamOptions {
                    Layout.fillWidth:   true
                    label:              qsTr("Use airspeed")
                    fact:               page._plane && sensor.type !== 0 ? stagedFacts.fact(sensor.prefix + "USE") : null
                    raw:                true
                    options: [
                        { text: qsTr("Do not use"), value: 0, on: !!sensor.use && sensor.use.rawValue === 0 },
                        { text: qsTr("Use"), value: 1, on: !!sensor.use && sensor.use.rawValue === 1 },
                        { text: qsTr("Only with the motor off"), value: 2, on: !!sensor.use && sensor.use.rawValue === 2 }
                    ]
                    caution:            !!sensor.use && sensor.use.rawValue === 0
                    description:        !sensor.use ? "" : sensor.use.rawValue === 0 ? qsTr("Only shown and logged: the plane does not fly by it")
                                                         : sensor.use.rawValue === 2 ? qsTr("For gliders with the tube behind the propeller") : ""
                }
                ParamOptions {
                    Layout.fillWidth:   true
                    divider:            true
                    label:              qsTr("Zero at the start")
                    fact:               sensor.pitot ? stagedFacts.fact(sensor.prefix + "SKIP_CAL") : null
                    raw:                true
                    options: [
                        { text: qsTr("At every start"), value: 0, on: !!sensor.skip && sensor.skip.rawValue === 0 },
                        { text: qsTr("Keep the last one"), value: 1, on: !!sensor.skip && sensor.skip.rawValue === 1 },
                        { text: qsTr("By hand, once after each start"), value: 2, on: !!sensor.skip && sensor.skip.rawValue === 2 }
                    ]
                    description:        !sensor.skip ? "" : sensor.skip.rawValue === 0 ? qsTr("Cover the tube from the wind while the vehicle starts")
                                                          : sensor.skip.rawValue === 1 ? qsTr("Calibrate it by hand at the first setup") : ""
                }
                ParamNumber {
                    Layout.fillWidth:   true
                    label:              qsTr("Airspeed ratio")
                    fact:               sensor.pitot ? stagedFacts.fact(sensor.prefix + "RATIO") : null
                    description:        qsTr("Higher: shows a higher speed")
                }
                ParamSwitch {
                    Layout.fillWidth:   true
                    label:              qsTr("Auto calibrate ratio in flight")
                    fact:               page._plane && sensor.pitot ? stagedFacts.fact(sensor.prefix + "AUTOCAL") : null
                    caution:            checked
                    description:        checked ? qsTr("Only for a calibration flight: switch it off after it") : ""
                }
                ParamNumber {
                    Layout.fillWidth:   true
                    divider:            true
                    label:              qsTr("Airspeed offset")
                    fact:               sensor.pitot ? stagedFacts.fact(sensor.prefix + "OFFSET") : null
                    description:        qsTr("The calibration sets it")
                }
                ParamChoice {
                    Layout.fillWidth:   true
                    label:              qsTr("Pitot tube order")
                    fact:               sensor.pitot ? stagedFacts.fact(sensor.prefix + "TUBE_ORDR") : null
                }
                ParamChoice {
                    Layout.fillWidth:   true
                    label:              qsTr("I2C bus")
                    fact:               page._onBus(sensor.type) ? stagedFacts.fact(sensor.prefix + "BUS") : null
                    description:        staged ? qsTr("Works after a reboot") : ""
                }
                ParamChoice {
                    Layout.fillWidth:   true
                    label:              qsTr("Analog pin")
                    fact:               sensor.type === 2 ? stagedFacts.fact(sensor.prefix + "PIN") : null
                }
                ParamNumber {
                    Layout.fillWidth:   true
                    label:              qsTr("PSI range")
                    // Only the drivers of the MS4525 and of the analog sensor read it
                    fact:               [1, 2].includes(sensor.type) ? stagedFacts.fact(sensor.prefix + "PSI_RANGE") : null
                    description:        qsTr("Change it only by the datasheet of the sensor")
                }
            }

            ColumnLayout {
                id:         column
                spacing:    0
                width:      configPage.pageWidth

                // ---- speeds
                ParamSection {
                    Layout.fillWidth:   true
                    visible:            page._speeds
                    heading:            qsTr("Airspeed Limits")

                    ThresholdScale {
                        objectName:         "airspeedSetup_scale"
                        Layout.fillWidth:   true
                        Layout.topMargin:   Math.round(ScreenTools.defaultFontPixelHeight * 0.5)
                        handles:            page._handles
                        from:               0
                        to:                 Math.ceil(Math.max(page._max ? page._max.value * 1.25 : 1, page._vMax, page._vCruise, page._vMin, page._vStall, 1))
                        // Of one unit with the limits, or not at all
                        current:            page._measured && page._min && page._nowFact.units === page._min.units ? page._nowFact.value : NaN
                        unit:               page._min ? page._min.units : ""
                        decimals:           0
                        topZone:            Theme.holdFill
                    }
                    ParamNote {
                        objectName: "airspeedSetup_problem"
                        visible:    text !== ""
                        warning:    true
                        text:       page._speedProblem
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        label:              qsTr("Stall airspeed")
                        fact:               page._stall
                        description:        Number(value) > 0 ? "" : qsTr("0: the minimum is used instead")
                    }
                    ParamNumber { Layout.fillWidth: true; label: qsTr("Minimum airspeed"); fact: page._min }
                    ParamNumber { Layout.fillWidth: true; label: qsTr("Cruise airspeed");  fact: page._cruise }
                    ParamNumber { Layout.fillWidth: true; label: qsTr("Maximum airspeed"); fact: page._max }
                }

                // ---- sensors
                ParamNote {
                    objectName: "airspeedSetup_shownOnly"
                    visible:    !page._plane && page._any
                    text:       qsTr("This vehicle only shows and logs the airspeed: it does not fly by it")
                }
                SensorSection {
                    objectName: "airspeedSetup_first"
                    prefix:     "ARSPD_"
                    heading:    qsTr("Primary Airspeed Sensor")
                }
                ParamNote {
                    visible:    page._plane && !page._any
                    text:       qsTr("Without a sensor the plane estimates its airspeed from the ground speed and the wind")
                }
                ParamNote {
                    visible:    page._measured && page._pitot(page._first)
                    text:       qsTr("To try it on the ground, blow gently towards the tube: the airspeed must rise")
                }
                SensorSection {
                    objectName: "airspeedSetup_second"
                    prefix:     "ARSPD2_"
                    heading:    qsTr("Second Airspeed Sensor")
                }
                ParamChoice {
                    Layout.fillWidth:   true
                    divider:            true
                    label:              qsTr("Primary sensor")
                    fact:               page._first !== 0 && page._second !== 0 ? stagedFacts.fact("ARSPD_PRIMARY") : null
                }

                // ---- watching
                ParamSection {
                    Layout.fillWidth:   true
                    visible:            page._plane && page._any
                    heading:            qsTr("Health Monitoring")

                    ParamNote {
                        objectName: "airspeedSetup_unwatched"
                        visible:    !page._watched
                        warning:    true
                        text:       qsTr("Nothing checks the sensor in flight: if the tube gets blocked, the plane believes it")
                    }
                    ParamNote {
                        objectName: "airspeedSetup_keeps"
                        visible:    page._watched && (page._options & 1) === 0
                        warning:    true
                        text:       qsTr("A sensor that fails the check is not switched off: the plane goes on flying by it")
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        label:              qsTr("Max airspeed/groundspeed difference")
                        fact:               stagedFacts.fact("ARSPD_WIND_MAX")
                        description:        Number(value) > 0 ? qsTr("Must be more than the strongest wind you fly in") : qsTr("0: not compared with the ground speed")
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        label:              qsTr("Warning threshold")
                        fact:               stagedFacts.fact("ARSPD_WIND_WARN")
                        description:        Number(value) > 0 || !page._byGround ? "" : qsTr("0: warns at the difference above")
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        label:              qsTr("EKF3 check")
                        fact:               (page._options & 8) !== 0 ? stagedFacts.fact("ARSPD_WIND_GATE") : null
                        description:        Number(value) > 0 ? qsTr("Lower: stricter, and a switched off sensor comes back later") : qsTr("0: off")
                    }
                    ParamNumber {
                        Layout.fillWidth:   true
                        label:              qsTr("Offset calibration error warning")
                        fact:               stagedFacts.fact("ARSPD_OFF_PCNT")
                        description:        Number(value) > 0 ? qsTr("Warns when the tube was probably not covered at the calibration") : qsTr("0: off")
                    }
                    ParamFlags {
                        Layout.fillWidth:   true
                        Layout.topMargin:   Math.round(ScreenTools.defaultFontPixelHeight * 0.4)
                        label:              qsTr("Airspeed Options")
                        fact:               stagedFacts.fact("ARSPD_OPTIONS")
                        entries: [
                            { text: qsTr("Switch off a failed sensor"), bit: 1 },
                            { text: qsTr("Switch it on again when it recovers"), bit: 2 },
                            { text: qsTr("Check with EKF3"), bit: 8 },
                            { text: qsTr("Without voltage correction"), bit: 4 },
                            { text: qsTr("Report the offset"), bit: 16 }
                        ]
                    }
                }
            }
        }
    }
}
