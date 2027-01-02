import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtCore

import QGroundControl
import QGroundControl.Controls

/// Power page of Vehicle Configuration for PX4 and ArduPilot: battery thresholds on a scale with the
/// measured voltage, then the parameters behind them. Every change is staged (StagedParameters).
/// Children are added below the battery sections (PX4: ESC calibration).
ColumnLayout {
    id: page

    /// FactPanelController of the page
    required property var controller
    /// Untranslated section id from the side navigation, or a search text
    property string sectionIdFilter

    default property alias extra: extraColumn.data

    readonly property var  vehicle:     controller.vehicle
    readonly property bool apm:         vehicle.apmFirmware
    readonly property var  stage:       QGroundControl.corePlugin.stagedParameters
    readonly property real _k:          ScreenTools.defaultFontPixelHeight / 16
    readonly property color _red:       Qt.alpha(Theme.danger, 0.85)
    readonly property color _amber:     Qt.alpha(Theme.warning, 0.85)

    /// [{ label, prefix, index }]; index = place in the vehicle's battery list
    readonly property var batteries: {
        const list = []
        for (let i = 0; i < 16; i++) {
            const label = apm && i > 8 ? String.fromCharCode(65 + i - 9) : String(i + 1)
            const prefix = !apm ? "BAT" + (i + 1) + "_" : i === 0 ? "BATT_" : "BATT" + label + "_"
            if (!controller.parameterExists(-1, prefix + (apm ? "MONITOR" : "SOURCE"))) {
                break
            }
            list.push({ label: label, prefix: prefix, index: i })
        }
        return list
    }
    property int selected: 0
    property bool _showOff: false
    readonly property int _offCount: batteries.filter((entry, i) => i !== selected && _off(entry)).length
    readonly property var    battery:   batteries.length > 0 ? batteries[Math.min(selected, batteries.length - 1)] : null

    readonly property bool _escOnly:    sectionIdFilter === "ESC PWM Calibration"

    onSectionIdFilterChanged: {
        const match = sectionIdFilter.match(/^Battery (\w)$/)
        const i = match ? batteries.findIndex(entry => entry.label === match[1])
                : sectionIdFilter === "Disabled Batteries" ? batteries.findIndex(entry => _off(entry)) : -1
        if (i >= 0) {
            selected = i
        }
    }

    function _param(name) {
        return controller.parameterExists(-1, name) ? controller.getParameterFact(-1, name, false) : null
    }
    function _batteryParam(name) {
        return battery ? _param(battery.prefix + name) : null
    }
    /// Staged value or the vehicle's; NaN when the parameter does not exist
    function _number(fact) {
        void(stage.revision)
        return fact ? Number((void(fact.value), stage.value(fact))) : NaN
    }
    function _off(entry) {
        const source = _param(entry.prefix + (apm ? "MONITOR" : "SOURCE"))
        return _number(source) === (apm ? 0 : -1)
    }

    // ---- telemetry of the selected battery
    readonly property var _telemetry: {
        void(vehicle.batteries.count)
        for (let i = 0; battery && i < vehicle.batteries.count; i++) {
            const group = vehicle.batteries.get(i)
            if (group && group.id.rawValue === battery.index) {
                return group
            }
        }
        return null
    }
    readonly property real _volts:   _telemetry && _telemetry.voltage.rawValue > 0.5 ? _telemetry.voltage.rawValue : NaN
    readonly property real _amps:    _telemetry && _telemetry.current.rawValue >= 0 ? _telemetry.current.rawValue : NaN
    readonly property real _percent: _telemetry && _telemetry.percentRemaining.rawValue >= 0 ? _telemetry.percentRemaining.rawValue : NaN

    // ---- parameters
    readonly property var _source:      _batteryParam(apm ? "MONITOR" : "SOURCE")
    readonly property var _lowVolt:     apm ? _batteryParam("LOW_VOLT") : null
    readonly property var _critVolt:    apm ? _batteryParam("CRT_VOLT") : null
    readonly property var _armVolt:     apm ? _batteryParam("ARM_VOLT") : null
    readonly property var _emptyCell:   apm ? null : _batteryParam("V_EMPTY")
    readonly property var _fullCell:    apm ? null : _batteryParam("V_CHARGED")
    readonly property var _cellCount:   apm ? null : _batteryParam("N_CELLS")
    readonly property var _lowPct:      apm ? null : _param("BAT_LOW_THR")
    readonly property var _critPct:     apm ? null : _param("BAT_CRIT_THR")
    readonly property var _emergPct:    apm ? null : _param("BAT_EMERGEN_THR")

    // ---- cells in series
    // ArduPilot has no parameter for it. It only sets the range of the scale and the per-cell text, so
    // it is kept on this computer, per vehicle and battery.
    Settings {
        id: cellSettings
        category: "DroneHub/PowerPage"
        property string cellsByBattery: "{}"
    }
    readonly property string _cellKey: vehicle.id + "/" + (battery ? battery.label : "")
    readonly property int _savedCells: {
        try {
            return Number(JSON.parse(cellSettings.cellsByBattery)[_cellKey]) || 0
        } catch (e) {
            return 0
        }
    }
    readonly property int _guessedCells: {
        const full = apm && battery && battery.index === 0 ? _number(_param("MOT_BAT_VOLT_MAX")) : NaN
        if (full > 0) {
            return Math.round(full / 4.2)
        }
        return isNaN(_volts) ? 0 : Math.ceil(_volts / 4.25)
    }
    // The estimate is taken once, or the scale would jump when a sagging pack crosses a cell boundary
    property int _estimate: 0
    on_GuessedCellsChanged: if (_estimate === 0) { _estimate = _guessedCells }
    on_CellKeyChanged:      _estimate = _guessedCells
    Component.onCompleted:  _estimate = _guessedCells
    readonly property int cells: apm ? (_savedCells > 0 ? _savedCells : _estimate) : Math.max(0, _number(_cellCount) || 0)

    function _saveCells(n) {
        let map = {}
        try {
            map = JSON.parse(cellSettings.cellsByBattery)
        } catch (e) {
            map = {}
        }
        map[_cellKey] = n
        cellSettings.cellsByBattery = JSON.stringify(map)
    }

    // Constant while the user drags: depends on the battery only
    readonly property var _voltHandles: {
        const list = []
        const add = (fact, label, factor, step, zone) => {
            if (fact) {
                list.push({ fact: fact, label: label, factor: factor, step: step, zone: zone })
            }
        }
        if (apm) {
            add(_critVolt, qsTr("Critical"), 1, 0.1, _red)
            add(_lowVolt, qsTr("Low"), 1, 0.1, _amber)
            add(_armVolt, qsTr("Arming allowed"), 1, 0.1, Theme.holdFill)
        } else if (cells > 0) {
            add(_emptyCell, qsTr("Empty"), cells, 0.01, _red)
            add(_fullCell, qsTr("Full"), cells, 0.01, Theme.scaleFill)
        }
        return list
    }
    readonly property var _pctHandles: {
        const list = []
        if (!apm && _emergPct && _critPct && _lowPct) {
            list.push({ fact: _emergPct, label: qsTr("Emergency"), factor: 1, step: 1, zone: _red })
            list.push({ fact: _critPct, label: qsTr("Critical"), factor: 1, step: 1, zone: Qt.alpha(Theme.danger, 0.55) })
            list.push({ fact: _lowPct, label: qsTr("Low"), factor: 1, step: 1, zone: _amber })
        }
        return list
    }
    readonly property var _voltValues: _voltHandles.map(handle => _number(handle.fact) * handle.factor).filter(v => v > 0)

    /// Thresholds in the wrong order, in words; empty when they are fine
    function _orderProblem(handles) {
        let last = null
        for (const handle of handles) {
            const v = _number(handle.fact)
            if (v > 0) {
                if (last && v <= last.v) {
                    return qsTr("\"%1\" must be lower than \"%2\"").arg(last.label).arg(handle.label)
                }
                last = { v: v, label: handle.label }
            }
        }
        return ""
    }
    function _offList(handles) {
        return handles.filter(handle => !(_number(handle.fact) > 0)).map(handle => handle.label)
    }

    spacing: 0

    component Heading: Text {
        Layout.fillWidth:   true
        Layout.topMargin:   Math.round(24 * page._k)
        Layout.bottomMargin: Math.round(4 * page._k)
        color:              Theme.textPrimary
        font.family:        Theme.fontFamilyUi
        font.pixelSize:     Math.round(17 * page._k)
        font.weight:        Font.DemiBold
        wrapMode:           Text.WordWrap
    }
    component Note: Text {
        Layout.fillWidth:   true
        color:              Theme.textOnGlassQuiet
        font.family:        Theme.fontFamilyUi
        font.pixelSize:     Math.round(13.5 * page._k)
        wrapMode:           Text.WordWrap
        visible:            text !== ""
    }
    component Divider: Rectangle {
        Layout.fillWidth:       true
        Layout.preferredHeight: 1
        color:                  Theme.rowDivider
    }

    /// Typed reading of an outside meter; works out the scale factor and stages it
    component MeterRow: ParamRow {
        id: meter
        property real   reading:    NaN     // what the vehicle measures now
        property string unit
        secondary:                  true
        description: isNaN(reading) ? qsTr("Appears when the vehicle measures it")
                                    : qsTr("The vehicle reads %1. Type what your meter shows").arg(reading.toFixed(2) + " " + unit)

        ParamNumberInput {
            id:                     meterInput
            Layout.preferredWidth:  Math.round(120 * page._k)
            units:                  meter.unit
            enabled:                !isNaN(meter.reading) && !page.stage.writing
        }
        SettingButton {
            text:       qsTr("Calculate")
            enabled:    meterInput.enabled && meterInput.text !== ""
            onClicked: {
                const measured = Number(meterInput.text.trim().replace(",", "."))
                // The reading came from the vehicle's own factor, not from a staged or an unconfirmed one
                const factor = page.stage.vehicleValue(meter.fact)
                meterInput._edited = false
                if (!(measured > 0) || !(meter.reading > 0.05)) {
                    meter.error = qsTr("Type a number above zero")
                } else if (!(factor > 0)) {
                    meter.error = qsTr("The vehicle uses a built-in value here: type the factor first and write it")
                } else {
                    meter.error = page.stage.set(meter.fact, (measured * factor / meter.reading).toFixed(6))
                }
            }
        }
    }

    // ---- battery choice
    Flow {
        Layout.fillWidth:   true
        Layout.topMargin:   Math.round(6 * page._k)
        spacing:            Math.round(8 * page._k)
        visible:            page.batteries.length > 1 && !page._escOnly

        Repeater {
            model: page.batteries
            AbstractButton {
                id:             tab
                required property int index
                required property var modelData
                readonly property bool current: page.selected === index
                readonly property bool off:     page._off(modelData)
                visible:        !off || current || page._showOff
                implicitHeight: Math.round(38 * page._k)
                implicitWidth:  tabText.implicitWidth + Math.round(30 * page._k)
                hoverEnabled:   !ScreenTools.isMobile
                focusPolicy:    Qt.TabFocus
                onClicked:      page.selected = index
                Accessible.role: Accessible.RadioButton
                Accessible.name: tabText.text
                background: Rectangle {
                    radius:         Math.round(12 * page._k)
                    color:          tab.current ? Theme.selectedFill : tab.hovered ? Theme.fieldHover : Theme.fieldFill
                    border.width:   1
                    border.color:   Theme.fieldEdge
                    FocusRing { shown: tab.visualFocus }
                }
                contentItem: Text {
                    id:                     tabText
                    text:                   qsTr("Battery %1").arg(tab.modelData.label) + (tab.off ? " · " + qsTr("off") : "")
                    color:                  tab.off ? Theme.textOnGlassQuiet : Theme.textPrimary
                    horizontalAlignment:    Text.AlignHCenter
                    verticalAlignment:      Text.AlignVCenter
                    font.family:            Theme.fontFamilyUi
                    font.pixelSize:         Math.round(14 * page._k)
                    font.weight:            tab.current ? Font.DemiBold : Font.Normal
                }
            }
        }
        SettingButton {
            implicitHeight: Math.round(38 * page._k)
            visible:        page._offCount > 0 && !page._showOff
            text:           qsTr("Turned off: %1").arg(page._offCount)
            onClicked:      page._showOff = true
        }
    }

    ColumnLayout {
        Layout.fillWidth:   true
        spacing:            0
        visible:            !!page.battery && !page._escOnly

        // ---- voltage scale
        Heading {
            text:       qsTr("Voltage thresholds")
            visible:    page._voltHandles.length > 0 || (!page.apm && page.cells === 0)
        }
        Note {
            text: {
                if (page.apm && page._voltHandles.length === 0) {
                    return ""
                }
                if (page.cells === 0) {
                    return page.apm ? "" : qsTr("Choose the number of cells first: the scale needs it")
                }
                const perCell = page._voltHandles.filter(handle => page._number(handle.fact) > 0)
                                    .map(handle => (page._number(handle.fact) * handle.factor / page.cells).toFixed(2))
                return qsTr("Drag a threshold or type it below.") + (perCell.length > 0 ? " " + qsTr("Per cell: %1 V").arg(perCell.join(", ")) : "")
            }
        }
        ThresholdScale {
            Layout.fillWidth:   true
            Layout.topMargin:   Math.round(14 * page._k)
            visible:            page._voltHandles.length > 0 && page.cells > 0
            handles:            page._voltHandles
            from:               Math.floor(Math.min(3.0 * page.cells, ...page._voltValues))
            to:                 Math.ceil(Math.max(4.35 * page.cells, ...page._voltValues))
            current:            page._volts
            unit:               "V"
            topZone:            !page.apm ? Theme.meterTrack : page._number(page._armVolt) > 0 ? Theme.scaleFillStrong : Theme.holdFill
        }
        Note {
            readonly property var _names: page._offList(page._voltHandles)
            text:   page.cells > 0 && _names.length > 0 ? qsTr("Off (0 V): %1. Type a voltage below to turn it on").arg(_names.join(", ")) : ""
            color:  Theme.warning
        }
        Note {
            text:   page._orderProblem(page._voltHandles)
            color:  Theme.warning
        }

        // ---- percent scale (PX4)
        Heading {
            text:       qsTr("Charge thresholds")
            visible:    page._pctHandles.length > 0
        }
        Note {
            text:       page._pctHandles.length > 0 ? qsTr("PX4 acts on the remaining charge. They are the same for every battery") : ""
        }
        ThresholdScale {
            Layout.fillWidth:   true
            Layout.topMargin:   Math.round(14 * page._k)
            visible:            page._pctHandles.length > 0
            handles:            page._pctHandles
            from:               0
            to:                 50
            current:            page._percent
            unit:               "%"
            decimals:           0
        }
        Note {
            text:   page._orderProblem(page._pctHandles)
            color:  Theme.warning
        }

        // ---- what the vehicle does
        Heading {
            text:       qsTr("When the battery runs low")
            visible:    lowAction.visible || px4Action.visible
        }
        ParamChoice {
            id:                 lowAction
            Layout.fillWidth:   true
            fact:               page.apm ? page._batteryParam("FS_LOW_ACT") : null
            label:              qsTr("At the low threshold")
            caution:            page._number(fact) === 0
            description:        caution ? qsTr("Only a warning: the vehicle keeps flying") : ""
        }
        Divider { visible: lowAction.visible }
        ParamChoice {
            Layout.fillWidth:   true
            fact:               page.apm ? page._batteryParam("FS_CRT_ACT") : null
            label:              qsTr("At the critical threshold")
            caution:            page._number(fact) === 0
            description:        caution ? qsTr("Only a warning: the vehicle keeps flying") : ""
        }
        Divider { visible: lowAction.visible }
        ParamNumber {
            Layout.fillWidth:   true
            fact:               page.apm ? page._batteryParam("LOW_TIMER") : null
            label:              qsTr("Delay")
            description:        qsTr("How long the voltage must stay below a threshold")
        }
        Note {
            // ArduPilot reads a delay of 0 as "never", not as "at once" (AP_BattMonitor_Backend::update_failsafes)
            text:   page._number(page.apm ? page._batteryParam("LOW_TIMER") : null) === 0
                    ? qsTr("With a delay of 0 the vehicle never reacts to the voltage thresholds. For a quick reaction set 1 s") : ""
            color:  Theme.warning
        }
        Divider { visible: lowAction.visible }
        ParamChoice {
            Layout.fillWidth:   true
            fact:               page.apm ? page._batteryParam("FS_VOLTSRC") : null
            label:              qsTr("Voltage to compare")
            description:        qsTr("Raw, or corrected for the sag under load")
        }
        ParamChoice {
            id:                 px4Action
            Layout.fillWidth:   true
            fact:               page.apm ? null : page._param("COM_LOW_BAT_ACT")
            label:              qsTr("Action")
            caution:            page._number(fact) === 0
            description:        caution ? qsTr("Only a warning: the vehicle keeps flying") : ""
        }

        // ---- battery
        Heading { text: qsTr("Battery") }
        ParamChoice {
            Layout.fillWidth:   true
            fact:               page._source
            label:              page.apm ? qsTr("Battery monitor") : qsTr("Source")
            description:        page.apm && page._number(fact) === 0 ? qsTr("Off. More settings appear after it is turned on and the autopilot is restarted") : ""
        }
        Divider { visible: capacity.visible }
        ParamNumber {
            id:                 capacity
            Layout.fillWidth:   true
            fact:               page._batteryParam("CAPACITY")
            label:              qsTr("Capacity")
            description:        page.apm ? "" : qsTr("-1 turns charge counting off")
        }
        Divider { visible: page.apm ? page.cells > 0 && page._voltHandles.length > 0 : !!page._cellCount }
        ParamChoice {
            Layout.fillWidth:   true
            fact:               page._cellCount
            label:              qsTr("Cells in series")
        }
        GridLayout {
            Layout.fillWidth:   true
            columns:            2
            columnSpacing:      Math.round(16 * page._k)
            visible:            page.apm && page.cells > 0 && page._voltHandles.length > 0

            ColumnLayout {
                Layout.fillWidth:       true
                Layout.preferredWidth:  1
                Layout.topMargin:       Math.round(9 * page._k)
                Layout.bottomMargin:    Math.round(9 * page._k)
                spacing:                Math.round(2 * page._k)
                Text {
                    text:           qsTr("Cells in series")
                    color:          Theme.textPrimary
                    font.family:    Theme.fontFamilyUi
                    font.pixelSize: Math.round(15 * page._k)
                    font.weight:    Font.Medium
                }
                Note {
                    text: qsTr("Only for the scale on this screen, not written to the vehicle")
                          + (page._savedCells > 0 ? "" : ". " + qsTr("Estimated: check it"))
                    font.pixelSize: Math.round(13 * page._k)
                }
            }
            ParamNumberInput {
                id:     cellInput
                text:   page.cells
                units:  "S"
                accept: (text) => {
                    const n = Math.round(Number(text))
                    const valid = n >= 1 && n <= 24
                    if (valid) {
                        page._saveCells(n)
                    }
                    cellInput.text = Qt.binding(() => page.cells)
                    return valid
                }
                Accessible.name: qsTr("Cells in series")
            }
        }

        // ---- the thresholds as numbers
        Heading {
            text:       qsTr("Thresholds as numbers")
            visible:    page._voltHandles.length > 0 || page._pctHandles.length > 0
        }
        Note {
            text:   [page._orderProblem(page._voltHandles), page._orderProblem(page._pctHandles)].filter(line => line !== "").join(". ")
            color:  Theme.warning
        }
        Repeater {
            model: page.apm ? [{ fact: page._armVolt, label: qsTr("Arming allowed"), text: qsTr("Below this voltage the vehicle refuses to arm. 0 = off") },
                               { fact: page._lowVolt, label: qsTr("Low"), text: qsTr("0 = off") },
                               { fact: page._critVolt, label: qsTr("Critical"), text: qsTr("0 = off") }]
                            : [{ fact: page._fullCell, label: qsTr("Full, per cell"), text: "" },
                               { fact: page._emptyCell, label: qsTr("Empty, per cell"), text: "" },
                               { fact: page._lowPct, label: qsTr("Low"), text: "" },
                               { fact: page._critPct, label: qsTr("Critical"), text: "" },
                               { fact: page._emergPct, label: qsTr("Emergency"), text: "" }]
            ColumnLayout {
                id: numberRow
                required property var modelData
                required property int index
                Layout.fillWidth:   true
                spacing:            0
                visible:            !!modelData.fact
                Divider { visible: numberRow.index > 0 }
                ParamNumber {
                    Layout.fillWidth:   true
                    fact:               numberRow.modelData.fact
                    label:              numberRow.modelData.label
                    description:        numberRow.modelData.text
                }
            }
        }

        // ---- calibration of the measurement
        Heading {
            text:       qsTr("Measurement")
            visible:    voltFactor.visible || ampFactor.visible || preset.visible
        }
        GridLayout {
            id:                 preset
            readonly property var modules: page.apm && voltFactor.visible && ampFactor.visible && ampOffset.fact
                                           && typeof page.controller.powerModulePresets === "function" ? page.controller.powerModulePresets() : []
            Layout.fillWidth:   true
            columns:            2
            visible:            modules.length > 0
            columnSpacing:      Math.round(16 * page._k)
            ColumnLayout {
                Layout.fillWidth:       true
                Layout.preferredWidth:  1
                Layout.topMargin:       Math.round(9 * page._k)
                Layout.bottomMargin:    Math.round(9 * page._k)
                spacing:                Math.round(2 * page._k)
                Text {
                    text:           qsTr("Power module")
                    color:          Theme.textPrimary
                    font.family:    Theme.fontFamilyUi
                    font.pixelSize: Math.round(15 * page._k)
                    font.weight:    Font.Medium
                }
                Note {
                    text:           qsTr("Fills in the three values below")
                    font.pixelSize: Math.round(13 * page._k)
                }
            }
            QGCComboBox {
                Layout.preferredWidth:  Math.round(240 * page._k)
                leftPadding:            Math.round(14 * page._k)
                enabled:                !page.stage.writing
                model:                  preset.modules.map(module => module.name)
                currentIndex: {
                    const v = page._number(voltFactor.fact), a = page._number(ampFactor.fact), o = page._number(ampOffset.fact)
                    return preset.modules.findIndex(m => Math.abs(m.voltMult - v) < 1e-3 && Math.abs(m.ampPerVolt - a) < 1e-3 && Math.abs(m.ampOffset - o) < 1e-3)
                }
                alternateText:          currentIndex < 0 ? qsTr("Other") : ""
                onActivated:            (index) => {
                    const module = preset.modules[index]
                    page.stage.set(voltFactor.fact, module.voltMult)
                    page.stage.set(ampFactor.fact, module.ampPerVolt)
                    page.stage.set(ampOffset.fact, module.ampOffset)
                }
                Accessible.name:        qsTr("Power module")
            }
        }
        Divider { visible: preset.visible }
        ParamNumber {
            id:                 voltFactor
            Layout.fillWidth:   true
            // ArduPilot: only for the analog monitors
            fact:               !page.apm ? page._batteryParam("V_DIV")
                                : [3, 4, 25].includes(page._number(page._source)) ? page._batteryParam("VOLT_MULT") : null
            label:              page.apm ? qsTr("Voltage multiplier") : qsTr("Voltage divider")
        }
        MeterRow {
            Layout.fillWidth:   true
            visible:            voltFactor.visible
            fact:               voltFactor.fact
            label:              qsTr("Check with a voltmeter")
            reading:            page._volts
            unit:               "V"
        }
        Divider { visible: ampFactor.visible }
        ParamNumber {
            id:                 ampFactor
            Layout.fillWidth:   true
            fact:               !page.apm ? page._batteryParam("A_PER_V")
                                : [4, 31].includes(page._number(page._source)) ? page._batteryParam("AMP_PERVLT") : null
            label:              qsTr("Amps per volt")
        }
        MeterRow {
            Layout.fillWidth:   true
            visible:            ampFactor.visible
            fact:               ampFactor.fact
            label:              qsTr("Check with an ammeter")
            reading:            page._amps > 0.05 ? page._amps : NaN
            unit:               "A"
        }
        Divider { visible: ampOffset.visible }
        ParamNumber {
            id:                 ampOffset
            Layout.fillWidth:   true
            fact:               page.apm && [4, 31].includes(page._number(page._source)) ? page._batteryParam("AMP_OFFSET") : null
            label:              qsTr("Current sensor offset")
        }
    }

    ColumnLayout {
        id:                 extraColumn
        Layout.fillWidth:   true
        spacing:            Math.round(8 * page._k)
    }
}
