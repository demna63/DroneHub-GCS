import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Shapes

import QGroundControl
import QGroundControl.Controls

import Custom

/// First page of Vehicle Configuration. "Map": the vehicle from above inside a ring with one arc per
/// setup page, and what is left to set up. "Details": the values of every page, as upstream shows them.
Item {
    id: _summaryRoot

    readonly property var   _vehicle:       QGroundControl.multiVehicleManager.activeVehicle
    readonly property var   _components:    _vehicle ? _vehicle.autopilotPlugin.vehicleComponents : []
    readonly property real  _k:             ScreenTools.defaultFontPixelHeight / 16
    readonly property bool  _roomForMap:    width >= 760 * _k && height >= 430 * _k
    property bool           _showDetails:   false
    property int            _hovered:       -1      // index into _parts
    property string         _hoveredPart:   ""      // part of the drawing under the pointer

    /// What a page is about, from the name of its QML file (component names are translated).
    /// rank = place on the ring, clockwise from the nose.
    readonly property var _kinds: [
        { match: /Sensor/,              part: "sensors",  rank: 0 },
        { match: /Airspeed/,            part: "sensors",  rank: 1 },
        { match: /Actuator|Motor/,      part: "motors",   rank: 2 },
        { match: /ESC/,                 part: "motors",   rank: 3 },
        { match: /Servo/,               part: "",         rank: 4 },
        { match: /Power/,               part: "power",    rank: 5 },
        { match: /Safety|Failsafe/,     part: "",         rank: 6 },
        { match: /Gimbal/,              part: "",         rank: 7 },
        { match: /Tuning/,              part: "",         rank: 10 },
        { match: /FlightBehavior/,      part: "",         rank: 11 },
        { match: /Joystick/,            part: "",         rank: 12 },
        { match: /Radio/,               part: "radio",    rank: 13 },
        { match: /FlightModes/,         part: "",         rank: 14 },
        { match: /Airframe|Frame|Heli/, part: "airframe", rank: 15 }
    ]

    function _kind(component) {
        const file = component.setupSource.toString().split("/").pop()
        for (const kind of _kinds) {
            if (kind.match.test(file)) {
                return kind
            }
        }
        return { part: "", rank: 8 }
    }

    /// [{ comp, part }] in ring order
    readonly property var _parts: {
        const list = []
        for (const comp of _components) {
            if (comp && comp.setupSource.toString() !== "") {
                const kind = _kind(comp)
                list.push({ comp: comp, part: kind.part, rank: kind.rank, order: list.length })
            }
        }
        return list.sort((a, b) => a.rank - b.rank || a.order - b.order)
    }
    readonly property int   _rightCount:    Math.ceil(_parts.length / 2)
    readonly property var   _pending:       _parts.filter(entry => _isPending(entry.comp))
    readonly property var   _pendingParts:  _pending.map(entry => entry.part).filter(part => part !== "")
    readonly property string _litPart:      _hovered >= 0 && _hovered < _parts.length ? _parts[_hovered].part : _hoveredPart

    /// setupComplete is read first: it is the one with a notify signal, requiresSetup has none
    function _isPending(comp) {
        return !comp.setupComplete && comp.requiresSetup
    }
    function _isDone(comp) {
        return comp.setupComplete && comp.requiresSetup
    }

    function _open(comp) {
        vehicleConfigView.showVehicleComponentPanel(comp)
    }

    function _openPart(part) {
        const entry = _parts.find(candidate => candidate.part === part)
        if (entry) {
            _open(entry.comp)
        }
    }

    /// Live value that belongs to the page; empty when there is nothing to measure
    function _live(entry) {
        const file = entry.comp.setupSource.toString()
        if (entry.part === "power") {
            const battery = _vehicle.batteries.count > 0 ? _vehicle.batteries.get(0) : null
            return battery && battery.voltage.rawValue > 0.5 ? battery.voltage.rawValue.toFixed(1) + " V" : ""
        }
        if (entry.part === "radio") {
            const rssi = _vehicle.rcRSSI.rawValue
            return rssi > 0 && rssi <= 100 ? "RSSI " + Math.round(rssi) + " %" : ""
        }
        if (entry.part === "airframe") {
            // The reported type can disagree with the configured rotors (PX4 without MAV_TYPE set)
            return topView.motorCount > 0 && topView.motorCount !== _vehicle.motorCount
                    ? qsTr("Motors: %1").arg(topView.motorCount) : _vehicle.vehicleTypeString
        }
        if (/Sensor/.test(file)) {
            const count = _vehicle.gps.count.rawValue
            return count > 0 && count < 255 ? "GPS " + count : ""
        }
        if (/FlightModes/.test(file)) {
            return qsTranslate("FlightModeName", _vehicle.flightMode)
        }
        return ""
    }

    // ---- header: what is left, and the two views
    Item {
        id:     header
        width:  parent.width
        height: narrow ? headerText.height + viewSwitch.height + Math.round(10 * _k) : Math.round(48 * _k)

        /// Text above, the switch below it
        readonly property bool narrow: width < 620 * _k

        Column {
            id:     headerText
            width:  header.narrow ? parent.width : parent.width - viewSwitch.width - Math.round(16 * _k)
            y:      header.narrow ? 0 : (parent.height - height) / 2

            Text {
                width:          parent.width
                text:           _pending.length === 0 ? qsTr("All setup steps are done") : qsTr("Setup steps left: %1").arg(_pending.length)
                color:          Theme.textPrimary
                elide:          Text.ElideRight
                font.family:    Theme.fontFamilyUi
                font.pixelSize: Math.round(19 * _k)
                font.weight:    Font.DemiBold
            }
            Text {
                width:          parent.width
                text:           _pending.length === 0 ? qsTr("A check mark: the required step is done. The other pages have none. This is not a preflight check") : _pending.map(entry => entry.comp.name).join(", ")
                color:          _pending.length === 0 ? Theme.textOnGlassQuiet : Theme.warning
                elide:          Text.ElideRight
                font.family:    Theme.fontFamilyUi
                font.pixelSize: Math.round(13.5 * _k)
            }
        }

        Rectangle {
            id:                     viewSwitch
            x:                      header.narrow ? 0 : parent.width - width
            y:                      header.narrow ? parent.height - height : (parent.height - height) / 2
            width:                  switchRow.width + Math.round(6 * _k)
            height:                 Math.round(40 * _k)
            radius:                 Math.round(13 * _k)
            color:                  Theme.fieldFill
            border.width:           1
            border.color:           Theme.fieldEdge

            Row {
                id:                 switchRow
                anchors.centerIn:   parent
                Repeater {
                    model: [_summaryRoot._roomForMap ? qsTr("Map") : qsTr("List"), qsTr("Details")]
                    AbstractButton {
                        id:             tab
                        required property int    index
                        required property string modelData
                        readonly property bool   current: _summaryRoot._showDetails === (index === 1)
                        height:         Math.round(34 * _k)
                        width:          tabText.implicitWidth + Math.round(34 * _k)
                        hoverEnabled:   !ScreenTools.isMobile
                        focusPolicy:    Qt.TabFocus
                        onClicked:      _summaryRoot._showDetails = index === 1
                        Accessible.role: Accessible.RadioButton
                        Accessible.name: modelData
                        background: Rectangle {
                            radius:         Math.round(10 * _k)
                            color:          tab.current ? "#38FFFFFF" : tab.hovered ? "#14FFFFFF" : "transparent"
                            border.width:   tab.visualFocus ? 1 : 0
                            border.color:   Theme.telemetryAccent
                        }
                        contentItem: Text {
                            id:                     tabText
                            text:                   tab.modelData
                            color:                  tab.current ? Theme.textPrimary : Theme.textOnGlass
                            horizontalAlignment:    Text.AlignHCenter
                            verticalAlignment:      Text.AlignVCenter
                            font.family:            Theme.fontFamilyUi
                            font.pixelSize:         Math.round(14 * _k)
                            font.weight:            tab.current ? Font.DemiBold : Font.Normal
                        }
                    }
                }
            }
        }
    }

    // ---- map
    component PartCard: AbstractButton {
        id: card
        property int partIndex: 0
        readonly property var  entry:   _summaryRoot._parts[partIndex]
        readonly property bool pending: !!entry && _summaryRoot._isPending(entry.comp)
        readonly property bool lit:     _summaryRoot._hovered === partIndex
                                        || (!!entry && entry.part !== "" && _summaryRoot._hoveredPart === entry.part)
        readonly property string live:  entry && !pending ? _summaryRoot._live(entry) : ""

        hoverEnabled:   !ScreenTools.isMobile
        focusPolicy:    Qt.TabFocus
        onHoveredChanged: {
            if (hovered) {
                _summaryRoot._hovered = partIndex
            } else if (_summaryRoot._hovered === partIndex) {
                _summaryRoot._hovered = -1
            }
        }
        onClicked:          _summaryRoot._open(entry.comp)
        Accessible.role:    Accessible.Button
        Accessible.name:    entry ? entry.comp.name + (pending ? ", " + qsTr("needs setup") : "") : ""

        background: Rectangle {
            radius:         Math.round(16 * _k)
            color:          card.pressed ? "#33FFFFFF" : card.lit ? "#26FFFFFF" : "#12FFFFFF"
            border.width:   1
            border.color:   card.lit || card.visualFocus ? Theme.telemetryAccent : card.pending ? Qt.alpha(Theme.warning, 0.6) : Theme.fieldEdge
        }
        contentItem: Item {
            QGCColoredImage {
                id:                     cardIcon
                x:                      Math.round(14 * _k)
                anchors.verticalCenter: parent.verticalCenter
                width:                  Math.round(22 * _k)
                height:                 width
                sourceSize.height:      height
                source:                 card.entry ? card.entry.comp.iconResource : ""
                color:                  card.lit ? Theme.telemetryAccent : Theme.textPrimary
            }
            Column {
                anchors.left:           cardIcon.right
                anchors.leftMargin:     Math.round(12 * _k)
                anchors.right:          stateIcon.visible ? stateIcon.left : parent.right
                anchors.rightMargin:    Math.round(8 * _k)
                anchors.verticalCenter: parent.verticalCenter

                Text {
                    width:          parent.width
                    text:           card.entry ? card.entry.comp.name : ""
                    color:          Theme.textPrimary
                    elide:          Text.ElideRight
                    font.family:    Theme.fontFamilyUi
                    font.pixelSize: Math.round(15 * _k)
                    // A long name gets smaller before it is cut
                    fontSizeMode:   Text.HorizontalFit
                    minimumPixelSize: Math.round(12 * _k)
                    font.weight:    Font.DemiBold
                }
                Text {
                    width:          parent.width
                    visible:        text !== ""
                    text:           card.pending ? qsTr("Needs setup") : card.live
                    color:          card.pending ? Theme.warning : Theme.textOnGlassQuiet
                    elide:          Text.ElideRight
                    font.family:    Theme.fontFamilyUi
                    font.pixelSize: Math.round(13 * _k)
                }
            }
            QGCColoredImage {
                id:                     stateIcon
                anchors.right:          parent.right
                anchors.rightMargin:    Math.round(14 * _k)
                anchors.verticalCenter: parent.verticalCenter
                width:                  Math.round(18 * _k)
                height:                 width
                sourceSize.height:      height
                visible:                card.pending || (!!card.entry && _summaryRoot._isDone(card.entry.comp))
                source:                 card.pending ? "/InstrumentValueIcons/exclamation-solid.svg" : "/InstrumentValueIcons/checkmark.svg"
                color:                  card.pending ? Theme.warning : Theme.textPrimary
            }
        }
    }

    Item {
        id:                 mapView
        anchors.top:        header.bottom
        anchors.topMargin:  Math.round(12 * _k)
        anchors.left:       parent.left
        anchors.right:      parent.right
        anchors.bottom:     nextStep.visible ? nextStep.top : parent.bottom
        anchors.bottomMargin: nextStep.visible ? Math.round(12 * _k) : 0
        visible:            !_summaryRoot._showDetails && _summaryRoot._roomForMap

        readonly property int  rows:        Math.max(1, _summaryRoot._rightCount)
        readonly property real cardWidth:   Math.round(Math.min(252 * _k, width * 0.27))
        readonly property real gap:         Math.round(8 * _k)
        readonly property real cardHeight:  Math.max(Math.round(40 * _k), Math.min(Math.round(66 * _k), (height - (rows - 1) * gap) / rows))
        readonly property real rowStep:     rows > 1 ? Math.min((height - cardHeight) / (rows - 1), cardHeight * 1.75) : 0
        readonly property real firstY:      (height - (rows - 1) * rowStep - cardHeight) / 2
        readonly property real radius:      Math.max(60, Math.min(height / 2 - 8 * _k, (width - 2 * cardWidth) / 2 - 44 * _k))
        readonly property real cx:          width / 2
        readonly property real cy:          height / 2

        /// Middle angle of an arc, degrees clockwise from the nose
        function angle(index) {
            return (index + 0.5) * 360 / _summaryRoot._parts.length
        }
        function cardY(index) {
            const right = index < _summaryRoot._rightCount
            // The left column runs bottom to top, so the leaders follow the ring without crossing
            const row = right ? index : _summaryRoot._parts.length - 1 - index
            return firstY + row * rowStep
        }
        function point(r, degrees) {
            const a = degrees * Math.PI / 180
            return Qt.point(cx + r * Math.sin(a), cy - r * Math.cos(a))
        }

        Rectangle {
            width:              mapView.radius * 2 + 20 * _k
            height:             width
            radius:             width / 2
            anchors.centerIn:   parent
            color:              "#660A0F10"
        }

        Repeater {
            model: mapView.visible ? _summaryRoot._parts.length : 0

            Shape {
                id:                     arc
                required property int   index
                readonly property var   entry:      _summaryRoot._parts[index]
                readonly property bool  pending:    !!entry && _summaryRoot._isPending(entry.comp)
                readonly property bool  lit:        _summaryRoot._hovered === index || (!!entry && entry.part !== "" && _summaryRoot._hoveredPart === entry.part)
                readonly property color tint:       lit ? Theme.telemetryAccent : pending ? Theme.warning : Theme.textPrimary
                readonly property real  mid:        mapView.angle(index)
                readonly property real  half:       180 / _summaryRoot._parts.length - 2.2
                readonly property bool  isRight:    index < _summaryRoot._rightCount

                anchors.fill:           parent
                preferredRendererType:  Shape.CurveRenderer

                ShapePath {
                    strokeColor:    Qt.alpha(arc.tint, arc.lit || arc.pending ? 1 : 0.82)
                    strokeWidth:    (arc.lit ? 7 : 5) * _k
                    fillColor:      "transparent"
                    capStyle:       ShapePath.RoundCap
                    PathSvg {
                        path: {
                            const a = mapView.point(mapView.radius, arc.mid - arc.half), b = mapView.point(mapView.radius, arc.mid + arc.half)
                            return `M${a.x} ${a.y}A${mapView.radius} ${mapView.radius} 0 0 1 ${b.x} ${b.y}`
                        }
                    }
                }
                ShapePath {
                    strokeColor:    Qt.alpha(arc.tint, arc.lit || arc.pending ? 0.9 : 0.32)
                    strokeWidth:    1.2
                    fillColor:      "transparent"
                    joinStyle:      ShapePath.RoundJoin
                    PathSvg {
                        path: {
                            const start = mapView.point(mapView.radius + 9 * _k, arc.mid)
                            const y = mapView.cardY(arc.index) + mapView.cardHeight / 2
                            const x = arc.isRight ? mapView.width - mapView.cardWidth : mapView.cardWidth
                            return `M${start.x} ${start.y}L${x + (arc.isRight ? -18 : 18) * _k} ${y}H${x}`
                        }
                    }
                }
            }
        }

        VehicleTopView {
            id:                 topView
            anchors.centerIn:   parent
            width:              (mapView.radius - 14 * _k) * 2
            height:             width
            vehicle:            _summaryRoot._vehicle
            highlighted:        _summaryRoot._litPart
            pending:            _summaryRoot._pendingParts
            onPartHovered:      (part) => _summaryRoot._hoveredPart = part
            onPartClicked:      (part) => _summaryRoot._openPart(part)
        }

        Repeater {
            model: mapView.visible ? _summaryRoot._parts.length : 0
            PartCard {
                required property int index
                partIndex:  index
                width:      mapView.cardWidth
                height:     mapView.cardHeight
                x:          index < _summaryRoot._rightCount ? mapView.width - width : 0
                y:          mapView.cardY(index)
            }
        }
    }

    // No room for the ring (phones): the same cards in columns
    QGCFlickable {
        anchors.fill:       mapView
        visible:            !_summaryRoot._showDetails && !_summaryRoot._roomForMap
        contentHeight:      cardGrid.height
        flickableDirection: Flickable.VerticalFlick
        clip:               true

        Grid {
            id:         cardGrid
            width:      parent.width
            columns:    Math.max(1, Math.floor(width / (210 * _k)))
            spacing:    Math.round(8 * _k)
            Repeater {
                model: _summaryRoot._roomForMap ? 0 : _summaryRoot._parts.length
                PartCard {
                    required property int index
                    partIndex:  index
                    width:      (cardGrid.width - (cardGrid.columns - 1) * cardGrid.spacing) / cardGrid.columns
                    height:     Math.round(56 * _k)
                }
            }
        }
    }

    // ---- next step
    AbstractButton {
        id:                         nextStep
        anchors.horizontalCenter:   parent.horizontalCenter
        anchors.bottom:             parent.bottom
        anchors.bottomMargin:       Math.round(6 * _k)
        width:                      nextText.implicitWidth + Math.round(56 * _k)
        height:                     Math.round(46 * _k)
        visible:                    !_summaryRoot._showDetails && _summaryRoot._pending.length > 0
        hoverEnabled:               !ScreenTools.isMobile
        focusPolicy:                Qt.TabFocus
        onClicked:                  _summaryRoot._open(_summaryRoot._nextComponent())
        Accessible.name:            nextText.text

        background: Rectangle {
            radius:         Math.round(16 * _k)
            color:          nextStep.pressed ? Qt.darker(Theme.brandPrimary, 1.2) : nextStep.hovered ? Qt.lighter(Theme.brandPrimary, 1.08) : Theme.brandPrimary
            border.width:   nextStep.visualFocus ? 2 : 0
            border.color:   Theme.telemetryAccent
        }
        contentItem: Text {
            id:                     nextText
            text:                   _summaryRoot._pending.length > 0 ? qsTr("Next: %1").arg(_summaryRoot._nextComponent().name) : ""
            color:                  Theme.textPrimary
            horizontalAlignment:    Text.AlignHCenter
            verticalAlignment:      Text.AlignVCenter
            font.family:            Theme.fontFamilyUi
            font.pixelSize:         Math.round(15.5 * _k)
            font.weight:            Font.DemiBold
        }
    }

    /// First unfinished page in the autopilot's own order (frame before sensors, sensors before radio)
    /// that no other page blocks
    function _nextComponent() {
        const waiting = []
        for (const comp of _components) {
            if (comp && comp.setupSource.toString() !== "" && _isPending(comp)) {
                waiting.push(comp)
            }
        }
        return waiting.find(comp => _vehicle.autopilotPlugin.prerequisiteSetup(comp) === "") ?? waiting[0] ?? null
    }

    // ---- details: the values of every page
    QGCFlickable {
        id:                 detailsView
        anchors.fill:       parent
        anchors.topMargin:  header.height + Math.round(12 * _k)
        visible:            _summaryRoot._showDetails
        contentHeight:      detailsGrid.height
        contentWidth:       width
        flickableDirection: Flickable.VerticalFlick
        clip:               true

        readonly property real minCardWidth: ScreenTools.defaultFontPixelWidth * (ScreenTools.isTinyScreen ? 28 : 36)

        GridLayout {
            id:             detailsGrid
            width:          detailsView.width
            columns:        Math.max(1, Math.floor((width + columnSpacing) / (detailsView.minCardWidth + columnSpacing)))
            columnSpacing:  Math.round(12 * _k)
            rowSpacing:     Math.round(12 * _k)

            Repeater {
                model: _summaryRoot._showDetails ? _summaryRoot._components : []

                Rectangle {
                    id:                     details
                    required property var   modelData

                    Layout.fillWidth:       true
                    Layout.fillHeight:      true
                    implicitWidth:          detailsView.minCardWidth
                    implicitHeight:         detailsColumn.implicitHeight + Math.round(24 * _k)
                    visible:                modelData.summaryQmlSource.toString() !== ""
                    radius:                 Math.round(16 * _k)
                    color:                  "#12FFFFFF"
                    border.width:           1
                    border.color:           _summaryRoot._isPending(modelData) ? Qt.alpha(Theme.warning, 0.6) : Theme.fieldEdge

                    ColumnLayout {
                        id:         detailsColumn
                        x:          Math.round(14 * _k)
                        y:          Math.round(12 * _k)
                        width:      parent.width - x * 2
                        spacing:    Math.round(8 * _k)

                        AbstractButton {
                            id:                 detailsTitle
                            Layout.fillWidth:   true
                            Layout.preferredHeight: Math.round(32 * _k)
                            enabled:            details.modelData.setupSource.toString() !== ""
                            focusPolicy:        Qt.TabFocus
                            onClicked:          _summaryRoot._open(details.modelData)
                            Accessible.name:    details.modelData.name

                            contentItem: Item {
                                Text {
                                    anchors.left:           parent.left
                                    anchors.right:          detailsArrow.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    text:                   details.modelData.name
                                    elide:                  Text.ElideRight
                                    color:                  _summaryRoot._isPending(details.modelData) ? Theme.warning : Theme.textPrimary
                                    font.family:            Theme.fontFamilyUi
                                    font.pixelSize:         Math.round(15.5 * _k)
                                    font.weight:            Font.DemiBold
                                }
                                QGCColoredImage {
                                    id:                     detailsArrow
                                    anchors.right:          parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    width:                  Math.round(18 * _k)
                                    height:                 width
                                    sourceSize.height:      height
                                    visible:                detailsTitle.enabled
                                    source:                 "/InstrumentValueIcons/cheveron-right.svg"
                                    color:                  Theme.textOnGlass
                                }
                            }
                        }
                        Loader {
                            Layout.fillWidth:       true
                            Layout.preferredWidth:  item ? item.implicitWidth : 0
                            Layout.preferredHeight: item ? item.implicitHeight : 0
                            source:                 details.modelData.summaryQmlSource

                            property var vehicleComponent: details.modelData
                        }
                    }
                }
            }
        }
    }
}
