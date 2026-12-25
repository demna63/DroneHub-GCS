import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls
import QGroundControl.AppSettings

/// One search for vehicle parameters, functions and pages, and app settings. A parameter opens in
/// place and its change is staged (StagedBar writes it). Flight commands only bring up their usual
/// slide to confirm. Everything else opens the page it belongs to.
Popup {
    id:             finder
    parent:         Overlay.overlay
    x:              Math.round((parent.width - width) / 2)
    y:              Math.round(_roomy ? ScreenTools.toolbarHeight + 28 * _k : 8 * _k)
    width:          Math.min(Math.round(760 * _k), parent.width - Math.round(24 * _k))
    height:         Math.min(contentColumn.implicitHeight, parent.height - y - Math.round((_roomy ? 40 : 8) * _k))
    padding:        0
    modal:          false
    focus:          true
    closePolicy:    Popup.CloseOnEscape | Popup.CloseOnPressOutside

    readonly property real _k:          ScreenTools.defaultFontPixelHeight / 16
    readonly property bool _roomy:      parent.height > 560 * _k
    readonly property var  _core:       QGroundControl.corePlugin
    readonly property var  _vehicle:    QGroundControl.multiVehicleManager.activeVehicle
    readonly property bool _paramsReady: !!_vehicle && _vehicle.parameterManager.parametersReady

    readonly property int  _perGroup:   6
    /// Pages, functions and app settings; built when the palette opens
    property var    _entries:   []
    /// [{ header } | { title, sub, icon, fact, run }]
    property var    _rows:      []
    property string _openParam: ""      // parameter that is open for editing

    onAboutToShow: {
        // A flight command that waits for its slide is dropped: the slide also takes the space bar
        globals.guidedControllerFlyView.closeAll()
        _entries = _collect()
        field.text = ""
        _openParam = ""
        _search()
    }
    onOpened: field.forceActiveFocus()
    onClosed: {
        _entries = []
        _rows = []
    }

    // ---- what can be found

    /// Opens a page through MainWindow's guard (unfinished input, running calibration)
    function _go(open) {
        return () => {
            if (mainWindow.allowViewSwitch()) {
                open()
            }
        }
    }

    function _command(list, action, available, title, words, icon) {
        const guided = globals.guidedControllerFlyView
        if (guided[available]) {
            list.push({ group: "function", title: title, words: words, icon: icon, sub: qsTr("Flight command: opens the slide to confirm"),
                        run: _go(() => {
                            mainWindow.showFlyView()
                            // It may have become unavailable while the list was open
                            if (guided[available]) {
                                guided.closeAll()
                                guided.confirmAction(guided[action])
                            }
                        }) })
        }
    }

    function _collect() {
        const list = []
        const add = (title, words, icon, sub, run, common = false) => list.push({ group: "function", title: title, words: words, icon: icon, sub: sub, run: run, common: common })
        const guided = globals.guidedControllerFlyView

        // Flight commands
        _command(list, "actionArm", "showArm", guided.armTitle, "arm motors შეიარაღება ძრავები", "/InstrumentValueIcons/lock-open.svg")
        _command(list, "actionDisarm", "showDisarm", guided.disarmTitle, "disarm motors განიარაღება ძრავები", "/InstrumentValueIcons/lock-closed.svg")
        _command(list, "actionTakeoff", "showTakeoff", guided.takeoffTitle, "takeoff აფრენა", "/res/takeoff.svg")
        _command(list, "actionLand", "showLand", guided.landTitle, "land დაშვება", "/res/land.svg")
        _command(list, "actionRTL", "showRTL", guided.rtlTitle, "rtl return home დაბრუნება სახლი", "/res/rtl.svg")
        _command(list, "actionPause", "showPause", guided.pauseTitle, "pause hold stop პაუზა", "/res/pause-mission.svg")
        _command(list, "actionStartMission", "showStartMission", guided.startMissionTitle, "start mission auto მისია", "/res/takeoff.svg")

        // Views and panels
        const view = qsTr("View")
        add(qsTr("Fly View"), "fly flight map ფრენა", "/qmlimages/PaperPlane.svg", view, _go(() => mainWindow.showFlyView()), true)
        add(qsTr("Plan View"), "plan mission waypoint გეგმა მისია", "/qmlimages/Plan.svg", view, _go(() => mainWindow.showPlanView()), true)
        add(qsTr("Preflight checklist"), "checklist preflight check ჩეკლისტი შემოწმება", "/InstrumentValueIcons/list-bullet.svg", view,
            _go(() => { mainWindow.showFlyView(); mainWindow.preFlightChecklistRequest() }), true)
        add(qsTr("Engineer panel"), "engineer motors current vibration ekf ინჟინერი ძრავები", "/InstrumentValueIcons/chart-bar.svg", view,
            _go(() => { mainWindow.showFlyView(); Theme.toggleEngineerPanel() }), true)
        add(qsTr("Camera panel"), "camera photo video კამერა", "/qmlimages/camera_video.svg", view,
            _go(() => { mainWindow.showFlyView(); Theme.toggleCameraPanel() }))

        // Vehicle Configuration
        const setup = qsTr("Vehicle Configuration")
        add(qsTr("Vehicle summary"), "setup summary map გამართვა მიმოხილვა", "/InstrumentValueIcons/wrench.svg", setup, _go(() => mainWindow.showVehicleConfig()), true)
        add(qsTr("Firmware"), "firmware flash upgrade", "/qmlimages/FirmwareUpgradeIcon.png", setup, _go(() => mainWindow.showFirmwarePage()))
        if (_paramsReady && !_vehicle.parameterManager.missingParameters) {
            add(qsTr("All parameters"), "parameters editor list პარამეტრები", "/qmlimages/subMenuButtonImage.png", setup,
                _go(() => mainWindow.showVehicleConfigParametersPage()), true)
            const components = _vehicle.autopilotPlugin.vehicleComponents
            for (let i = 0; i < components.length; i++) {
                const component = components[i]
                if (!component || component.setupSource.toString() === "") {
                    continue
                }
                const file = component.vehicleConfigJson ? component.vehicleConfigJson.toString().split("/").pop() : ""
                add(component.name, component.setupSource.toString().split("/").pop().replace(".qml", "") + " " + component.description,
                    component.iconResource, setup, _go(() => mainWindow.showVehicleConfigSection(i, -1)))
                const sections = component.sectionIds
                for (let j = 0; j < sections.length; j++) {
                    const id = sections[j]
                    const title = file !== "" ? qsTranslate(file, id)
                                : typeof component.sectionDisplayName === "function" ? component.sectionDisplayName(id) : id
                    const words = component.sectionKeywords[id] ?? []
                    add(title, id + " " + words.join(" ") + (file !== "" ? " " + words.map(word => qsTranslate(file, word)).join(" ") : ""),
                        component.iconResource, setup + " \u203A " + component.name, _go(() => mainWindow.showVehicleConfigSection(i, j)))
                }
            }
        }

        // Analyze Tools
        for (const page of _core.analyzePages) {
            if (!page.requiresVehicle || _vehicle) {
                add(page.title, page.url.toString().split("/").pop().replace("Page.qml", ""), page.icon, qsTr("Analyze Tools"),
                    _go(() => mainWindow.showAnalyzePage(page)))
            }
        }

        add(qsTr("Application Settings"), "settings options preferences", "/qmlimages/CogWheel.svg", qsTr("App"), _go(() => mainWindow.showSettingsTool()), true)

        // Application Settings: pages, their sections, single settings
        for (let i = 0; i < settingsPages.count; i++) {
            const page = settingsPages.get(i)
            if (page.name === "Divider" || (typeof page.pageVisible === "function" && !page.pageVisible())) {
                continue
            }
            const key = page.nameKey
            const name = page.name
            const icon = page.iconUrl
            const setting = (title, words, sub, section, fact) => list.push({ group: "setting", title: title, words: words, icon: icon, sub: sub,
                    fact: fact, run: _go(() => mainWindow.showSettingsTool(key, section)) })
            setting(name, key, qsTr("Application Settings"), -1, null)
            const sections = typeof page.sections === "function" ? page.sections().filter(section => section.visible) : []
            for (const section of sections) {
                if (section.name !== name) {
                    setting(section.name, section.searchTerms.join(" "), name, section.index, null)
                }
            }
            const facts = typeof page.facts === "function" ? page.facts() : []
            for (const fact of facts) {
                if (fact && fact.userVisible) {
                    setting(fact.label !== "" ? fact.label : fact.shortDescription, fact.name + " " + fact.shortDescription, name, -1, fact)
                }
            }
        }
        return list
    }

    // ---- search

    function _search() {
        const query = field.text.trim()
        const groups = [{ title: qsTr("Functions"), key: "function", hits: [] },
                        { title: qsTr("Vehicle parameters"), key: "param", hits: [] },
                        { title: qsTr("App settings"), key: "setting", hits: [] }]
        if (query === "") {
            // Nothing typed: the places people go most. No flight commands, so Enter alone never starts one
            groups[0].title = qsTr("Go to")
            groups[0].hits = _entries.filter(entry => entry.common)
        } else {
            for (const group of groups) {
                if (group.key === "param") {
                    group.hits = _core.searchParameters(query, _perGroup).map(hit => ({ score: hit.score, title: hit.fact.shortDescription || hit.fact.name,
                                                                                        param: hit.fact.name, fact: hit.fact }))
                } else {
                    group.hits = _entries.filter(entry => entry.group === group.key)
                                         .map(entry => ({ score: _core.searchScore(query, entry.title, entry.words), title: entry.title, sub: entry.sub,
                                                          icon: entry.icon, fact: entry.fact, run: entry.run }))
                                         .filter(hit => hit.score > 0).sort((a, b) => b.score - a.score).slice(0, _perGroup)
                }
            }
            groups.sort((a, b) => (b.hits.length > 0 ? b.hits[0].score : 0) - (a.hits.length > 0 ? a.hits[0].score : 0))
        }
        const rows = []
        for (const group of groups) {
            if (group.hits.length > 0) {
                rows.push({ header: group.title })
                rows.push(...group.hits)
            }
        }
        _openParam = ""
        _rows = rows
        list.currentIndex = rows.length > 1 ? 1 : -1
        list.positionViewAtBeginning()
    }

    function _step(direction) {
        let i = list.currentIndex + direction
        while (i >= 0 && i < _rows.length && _rows[i].header !== undefined) {
            i += direction
        }
        if (i >= 0 && i < _rows.length) {
            list.currentIndex = i
        }
    }

    function _activate(index) {
        const row = index >= 0 && index < _rows.length ? _rows[index] : null
        if (!row || row.header !== undefined) {
            return
        }
        list.currentIndex = index
        if (row.param !== undefined) {
            _openParam = _openParam === row.param ? "" : row.param
            return
        }
        const run = row.run
        close()
        Qt.callLater(run)
    }

    SettingsPagesModel { id: settingsPages }

    // Leaving the vehicle invalidates its parameters
    Connections {
        target: QGroundControl.multiVehicleManager
        function onActiveVehicleChanged() { finder.close() }
    }

    background: Rectangle {
        radius:         Math.round(24 * finder._k)
        color:          "#FA121B1D"
        border.width:   1
        border.color:   Theme.glassEdge
    }

    component Hint: Row {
        property string keys
        property string text
        spacing: Math.round(7 * finder._k)
        Rectangle {
            width:  keyText.implicitWidth + Math.round(12 * finder._k)
            height: Math.round(22 * finder._k)
            radius: Math.round(6 * finder._k)
            color:  Theme.fieldHover
            Text {
                id:                 keyText
                anchors.centerIn:   parent
                text:               parent.parent.keys
                color:              Theme.textPrimary
                font.family:        Theme.fontFamilyUi
                font.pixelSize:     Math.round(12.5 * finder._k)
            }
        }
        Text {
            height:             Math.round(22 * finder._k)
            verticalAlignment:  Text.AlignVCenter
            text:               parent.text
            color:              Theme.textOnGlassQuiet
            font.family:        Theme.fontFamilyUi
            font.pixelSize:     Math.round(13 * finder._k)
        }
    }

    contentItem: ColumnLayout {
        id:         contentColumn
        spacing:    0

        /// Theme.inSettingsPage(): drop-downs take the size of the settings pages
        readonly property bool flatSettingsGroups: true

        // ---- field
        Item {
            Layout.fillWidth:       true
            Layout.preferredHeight: Math.round((finder._roomy ? 64 : 50) * finder._k)

            QGCColoredImage {
                id:                     searchIcon
                x:                      Math.round(22 * finder._k)
                anchors.verticalCenter: parent.verticalCenter
                width:                  Math.round(20 * finder._k)
                height:                 width
                sourceSize.height:      height
                source:                 "/InstrumentValueIcons/search.svg"
                color:                  Theme.textOnGlass
            }
            TextField {
                id:                     field
                anchors.fill:           parent
                anchors.leftMargin:     Math.round(54 * finder._k)
                anchors.rightMargin:    Math.round(54 * finder._k)
                verticalAlignment:      TextInput.AlignVCenter
                placeholderText:        qsTr("Parameter, function or setting")
                placeholderTextColor:   Theme.textOnGlassQuiet
                color:                  Theme.textPrimary
                selectionColor:         Theme.brandPrimary
                selectedTextColor:      Theme.textPrimary
                selectByMouse:          true
                inputMethodHints:       Qt.ImhNoPredictiveText
                font.family:            Theme.fontFamilyUi
                font.pixelSize:         Math.round(19 * finder._k)
                background:             Item { }
                onTextChanged:          if (finder.visible) { finder._search() }
                Keys.onDownPressed:     finder._step(1)
                Keys.onUpPressed:       finder._step(-1)
                Keys.onReturnPressed:   finder._activate(list.currentIndex)
                Keys.onEnterPressed:    finder._activate(list.currentIndex)
                Accessible.name:        qsTr("Search")
            }
            AbstractButton {
                anchors.right:          parent.right
                anchors.rightMargin:    Math.round(8 * finder._k)
                anchors.verticalCenter: parent.verticalCenter
                width:                  Math.round(44 * finder._k)
                height:                 width
                focusPolicy:            Qt.TabFocus
                onClicked:              finder.close()
                Accessible.name:        qsTr("Close")
                contentItem: Item {
                    QGCColoredImage {
                        anchors.centerIn:   parent
                        width:              Math.round(17 * finder._k)
                        height:             width
                        sourceSize.height:  height
                        source:             "/InstrumentValueIcons/close.svg"
                        color:              Theme.textOnGlass
                    }
                }
            }
        }
        Rectangle {
            Layout.fillWidth:       true
            Layout.preferredHeight: 1
            color:                  Theme.rowDivider
        }

        // ---- results
        Text {
            Layout.fillWidth:   true
            Layout.margins:     Math.round(24 * finder._k)
            visible:            finder._rows.length === 0
            text:               qsTr("Nothing found") + (finder._paramsReady ? "" : ". " + qsTr("Vehicle parameters appear when a vehicle is connected"))
            color:              Theme.textOnGlass
            wrapMode:           Text.WordWrap
            font.family:        Theme.fontFamilyUi
            font.pixelSize:     Math.round(15 * finder._k)
        }
        ListView {
            id:                     list
            Layout.fillWidth:       true
            Layout.fillHeight:      true
            Layout.preferredHeight: contentHeight + topMargin + bottomMargin
            visible:                finder._rows.length > 0
            topMargin:              Math.round(6 * finder._k)
            bottomMargin:           topMargin
            model:                  finder._rows
            clip:                   true
            boundsBehavior:         Flickable.StopAtBounds
            // At most a dozen and a half rows; all of them give the exact height
            cacheBuffer:            10000
            highlightMoveDuration:  0
            ScrollBar.vertical:     ScrollBar { }

            delegate: Item {
                id: rowItem
                required property int index
                required property var modelData
                readonly property bool isHeader:    modelData.header !== undefined
                readonly property bool isParam:     modelData.param !== undefined
                readonly property bool current:     ListView.isCurrentItem && !isHeader
                readonly property bool editing:     isParam && finder._openParam === modelData.param

                width:  ListView.view.width
                height: isHeader ? Math.round(32 * finder._k) : editing ? editor.height + Math.round(16 * finder._k) : Math.round(56 * finder._k)

                Text {
                    visible:            rowItem.isHeader
                    x:                  Math.round(22 * finder._k)
                    height:             parent.height
                    verticalAlignment:  Text.AlignVCenter
                    text:               rowItem.isHeader ? rowItem.modelData.header : ""
                    color:              Theme.textOnGlassQuiet
                    font.family:        Theme.fontFamilyUi
                    font.pixelSize:     Math.round(13 * finder._k)
                }

                AbstractButton {
                    id:                 rowButton
                    visible:            !rowItem.isHeader
                    anchors.fill:       parent
                    anchors.leftMargin: Math.round(9 * finder._k)
                    anchors.rightMargin: Math.round(9 * finder._k)
                    hoverEnabled:       !ScreenTools.isMobile
                    focusPolicy:        Qt.NoFocus
                    onClicked:          finder._activate(rowItem.index)
                    Accessible.name:    rowItem.isHeader ? "" : rowItem.modelData.title

                    background: Rectangle {
                        radius: Math.round(14 * finder._k)
                        color:  rowItem.current ? "#26FFFFFF" : rowButton.hovered ? "#12FFFFFF" : "transparent"
                    }
                    contentItem: Item {
                        visible: !rowItem.editing

                        QGCColoredImage {
                            id:                     rowIcon
                            x:                      Math.round(14 * finder._k)
                            anchors.verticalCenter: parent.verticalCenter
                            width:                  Math.round(20 * finder._k)
                            height:                 width
                            sourceSize.height:      height
                            source:                 rowItem.isHeader ? "" : rowItem.isParam ? "/InstrumentValueIcons/tuning.svg" : rowItem.modelData.icon
                            color:                  rowItem.current ? Theme.telemetryAccent : Theme.textPrimary
                        }
                        Column {
                            anchors.left:           rowIcon.right
                            anchors.leftMargin:     Math.round(14 * finder._k)
                            anchors.right:          valueText.left
                            anchors.rightMargin:    Math.round(12 * finder._k)
                            anchors.verticalCenter: parent.verticalCenter
                            Text {
                                width:          parent.width
                                text:           rowItem.isHeader ? "" : rowItem.modelData.title
                                color:          Theme.textPrimary
                                elide:          Text.ElideRight
                                font.family:    Theme.fontFamilyUi
                                font.pixelSize: Math.round(15 * finder._k)
                                font.weight:    Font.Medium
                            }
                            Text {
                                width:          parent.width
                                text:           rowItem.isHeader ? "" : rowItem.isParam ? rowItem.modelData.param : rowItem.modelData.sub
                                color:          Theme.textOnGlassQuiet
                                elide:          Text.ElideRight
                                font.family:    Theme.fontFamilyUi
                                font.pixelSize: Math.round(13 * finder._k)
                            }
                        }
                        Text {
                            id:                     valueText
                            anchors.right:          parent.right
                            anchors.rightMargin:    Math.round(14 * finder._k)
                            anchors.verticalCenter: parent.verticalCenter
                            width:                  Math.min(implicitWidth, parent.width * 0.4)
                            elide:                  Text.ElideRight
                            text: {
                                const fact = rowItem.isHeader ? null : rowItem.modelData.fact
                                return fact ? (fact.typeIsBool ? (fact.value ? qsTr("On") : qsTr("Off"))
                                                               : fact.enumOrValueString + (fact.enumStrings.length > 0 || fact.units === "" ? "" : " " + fact.units)) : ""
                            }
                            color:                  Theme.textOnGlassStrong
                            font.family:            Theme.fontFamilyUi
                            font.pixelSize:         Math.round(14.5 * finder._k)
                        }
                    }
                }

                // ---- a parameter opened in place
                Loader {
                    id:     editor
                    x:      Math.round(23 * finder._k)
                    y:      Math.round(8 * finder._k)
                    width:  parent.width - x * 2
                    active: rowItem.editing
                    sourceComponent: {
                        const fact = rowItem.isParam ? rowItem.modelData.fact : null
                        return !fact ? null : fact.readOnly || fact.bitmaskStrings.length > 0 ? readOnlyEditor
                                     : fact.enumStrings.length > 0 ? choiceEditor : numberEditor
                    }
                    onLoaded: if (item.focusInput) { item.focusInput() }

                    readonly property var    fact:  rowItem.isParam ? rowItem.modelData.fact : null
                    readonly property string about: {
                        if (!fact) {
                            return ""
                        }
                        const text = fact.longDescription.replace(/\s+/g, " ").trim()
                        const range = fact.enumStrings.length === 0 && !fact.minIsDefaultForType && !fact.maxIsDefaultForType
                                    ? qsTr("From %1 to %2").arg(fact.minString).arg(fact.maxString) : ""
                        return [text.length > 240 ? text.substring(0, 237) + "\u2026" : text, range].filter(part => part !== "").join(/[.\u2026]$/.test(text) || text.length > 240 ? " " : ". ")
                    }
                }
            }
        }

        Component {
            id: numberEditor
            ParamNumber {
                fact:           parent ? parent.fact : null
                label:          fact ? fact.shortDescription : ""
                description:    parent ? parent.about : ""
            }
        }
        Component {
            id: choiceEditor
            ParamChoice {
                fact:           parent ? parent.fact : null
                label:          fact ? fact.shortDescription : ""
                description:    parent ? parent.about : ""
            }
        }
        // Flags have no single value to type; the parameter list has an editor for them
        Component {
            id: readOnlyEditor
            ParamRow {
                fact:           parent ? parent.fact : null
                label:          fact ? fact.shortDescription : ""
                description:    fact && fact.readOnly ? qsTr("Read only") : qsTr("A set of flags. It is edited in the list of all parameters")
                SettingButton {
                    text:       qsTr("All parameters")
                    onClicked: {
                        finder.close()
                        Qt.callLater(finder._go(() => mainWindow.showVehicleConfigParametersPage()))
                    }
                }
            }
        }

        // ---- changes that wait
        Loader {
            Layout.fillWidth:   true
            Layout.margins:     active ? Math.round(9 * finder._k) : 0
            readonly property var stage: finder._core.stagedParameters
            active:             finder.visible && (stage.count > 0 || stage.message !== "")
            visible:            active
            sourceComponent:    Component { StagedBar { } }
        }

        // ---- keys
        Rectangle {
            Layout.fillWidth:       true
            Layout.preferredHeight: 1
            color:                  Theme.rowDivider
            visible:                hints.visible
        }
        Item {
            id:                     hints
            Layout.fillWidth:       true
            Layout.preferredHeight: Math.round(44 * finder._k)
            visible:                !ScreenTools.isMobile && finder._roomy && finder.width > 560 * finder._k
            Row {
                x:                      Math.round(22 * finder._k)
                anchors.verticalCenter: parent.verticalCenter
                spacing:                Math.round(20 * finder._k)
                Hint { keys: "\u2191 \u2193"; text: qsTr("Move") }
                Hint { keys: "\u21B5"; text: qsTr("Open") }
            }
            Hint {
                anchors.right:          parent.right
                anchors.rightMargin:    Math.round(22 * finder._k)
                anchors.verticalCenter: parent.verticalCenter
                keys:                   "esc"
                text:                   qsTr("Close")
            }
        }
    }
}
