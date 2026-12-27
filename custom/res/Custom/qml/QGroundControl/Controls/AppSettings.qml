import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window

import QGroundControl
import QGroundControl.Controls
import QGroundControl.AppSettings

import Custom

/// Application Settings on glass over the running Fly View. MainWindow leaves the map and the HUD
/// visible in the strip to the right of `sideInset`; without room for that strip the page takes the
/// whole width and the map stays only as the blurred background.
Item {
    id:     settingsView
    z:      QGroundControl.zOrderTopMost

    /// Right edge of the panels while the flight stays visible next to them, otherwise 0
    readonly property real sideInset:   _split ? pagePanel.x + pagePanel.width : 0

    readonly property bool _compact:    height < _defaultTextHeight * 35 || width < _defaultTextHeight * 56
    readonly property real _k:          _defaultTextHeight / 16 * (_compact ? 0.86 : 1)
    readonly property real _edge:       Math.round((_compact ? 12 : 20) * _k)
    readonly property real _gap:        Math.round((_compact ? 8 : 12) * _k)
    readonly property real _navWidth:   Math.round((_compact ? 176 : 248) * _k)
    /// The compact instrument cluster needs about 540 px
    readonly property real _flightWidth: Math.round(556 * _k)
    readonly property var  _map:        globals.settingsGlassSource
    /// Tables of long lines take the whole width; the flight is not shown beside them
    readonly property bool _widePage:   _selectedPageIndex >= 0 && String(settingsPagesModel.get(_selectedPageIndex).url).endsWith("AppLogging.qml")
    readonly property bool _split:      !_widePage && !!_map && globals.settingsOverFlyView && width - _edge - _navWidth - _gap - _flightWidth >= 540 * _k
    readonly property var  _vehicle:    QGroundControl.multiVehicleManager.activeVehicle

    /// Pages by what the operator is doing. Pages missing here land in the last group.
    readonly property var _groups: [
        { title: qsTr("App"),        pages: ["General", "3D View", "Help"] },
        { title: qsTr("Flight"),     pages: ["Fly View", "Plan View", "Maps", "Video"] },
        { title: qsTr("Connection"), pages: ["Comm Links", "Telemetry", "NTRIP/RTK", "ADSB Server", "Remote ID", "Claude"] },
        { title: qsTr("Records"),    pages: ["App Logging", "App Log Viewer", "PX4 Log Transfer"] }
    ]

    function _groupPages(groupIndex) {
        const known = groupIndex < _groups.length ? _groups[groupIndex].pages : null
        const found = []
        for (let i = 0; i < settingsPagesModel.count; i++) {
            const entry = settingsPagesModel.get(i)
            if (entry.name === "Divider") {
                continue
            }
            if (known ? known.includes(entry.nameKey) : !_groups.some(group => group.pages.includes(entry.nameKey))) {
                found.push(i)
            }
        }
        return known ? found.sort((a, b) => known.indexOf(settingsPagesModel.get(a).nameKey) - known.indexOf(settingsPagesModel.get(b).nameKey)) : found
    }

    function _changedCount(pageIndex) {
        const entry = pageIndex >= 0 ? settingsPagesModel.get(pageIndex) : null
        if (!entry || typeof entry.facts !== "function") {
            return 0
        }
        return entry.facts().filter(fact => fact && fact.userVisible && !fact.typeIsString
                                            && fact.defaultValueAvailable && !fact.valueEqualsDefault).length
    }

    readonly property real _defaultTextHeight:  ScreenTools.defaultFontPixelHeight

    property int  _selectedPageIndex: -1
    property int  _selectedSectionIndex: -1
    property string _searchQuery: ""

    function _pageSections(entry) {
        return entry && typeof entry.sections === "function" ? entry.sections() : []
    }

    function _pageAvailable(entry) {
        if (!entry || entry.name === "Divider" ||
                (typeof entry.pageVisible === "function" && !entry.pageVisible())) {
            return false
        }

        var sections = _pageSections(entry)
        return sections.length === 0 || sections.some(function(section) { return section.visible })
    }

    function _sectionAvailable(sections, sectionIndex) {
        if (sectionIndex === -1) return true
        for (var i = 0; i < sections.length; i++) {
            if (sections[i].index === sectionIndex) return sections[i].visible
        }
        return false
    }

    // Search: returns array of matching section indices for a page, or empty if no match
    function _matchingSections(pageIndex) {
        var query = _searchQuery.toLowerCase().trim()
        if (query === "") return []  // empty = no filtering

        var entry = settingsPagesModel.get(pageIndex)
        if (!_pageAvailable(entry)) return []

        var sections = _pageSections(entry)
        var matches = []
        for (var i = 0; i < sections.length; i++) {
            if (!sections[i].visible) continue
            for (var j = 0; j < sections[i].searchTerms.length; j++) {
                if (sections[i].searchTerms[j].indexOf(query) !== -1) {
                    matches.push(sections[i].index)
                    break
                }
            }
        }
        return matches
    }

    // Does this page have any search matches? (or is search empty = show all)
    function _pageMatchesSearch(pageIndex) {
        if (_searchQuery.trim() === "") return true
        return _matchingSections(pageIndex).length > 0
    }

    function _navigateTo(pageIndex, sectionIndex) {
        var entry = settingsPagesModel.get(pageIndex)
        if (!entry || entry.name === "Divider") return
        if (!_pageAvailable(entry)) return
        if (!_sectionAvailable(_pageSections(entry), sectionIndex)) return

        var url = entry.url
        _selectedSectionIndex = sectionIndex

        if (_selectedPageIndex !== pageIndex) {
            _selectedPageIndex = pageIndex
            Theme.settingsOnlyChanged = false
            rightPanel.source = url
        }

        // Apply section filter after the page is loaded
        if (rightPanel.item && typeof rightPanel.item.sectionFilter !== "undefined") {
            rightPanel.item.sectionFilter = sectionIndex
        }
    }

    function _navigateToFirstAvailablePage() {
        for (var i = 0; i < settingsPagesModel.count; i++) {
            if (_pageAvailable(settingsPagesModel.get(i))) {
                _navigateTo(i, -1)
                return
            }
        }

        _selectedPageIndex = -1
        _selectedSectionIndex = -1
        rightPanel.source = ""
    }

    // settingsPage is the untranslated page name from SettingsPages.json; section -1 = the whole page
    function showSettingsPage(settingsPage, section = -1) {
        for (var i = 0; i < settingsPagesModel.count; i++) {
            var entry = settingsPagesModel.get(i)
            if (entry && entry.nameKey === settingsPage) {
                _navigateTo(i, section)
                break
            }
        }
    }

    // This need to block click event leakage to underlying map.
    DeadMouseArea {
        anchors.fill: parent
    }

    Component.onDestruction: {
        Theme.settingsOnlyChanged = false
        Theme.settingsNarrow = false
    }

    Binding {
        target:     Theme
        property:   "settingsNarrow"
        value:      pagePanel.width < settingsView._defaultTextHeight * 34
    }

    Component.onCompleted: {
        // Find and select the default page
        var targetUrl = globals.commingFromRIDIndicator
            ? "qrc:/qml/QGroundControl/AppSettings/RemoteIDSettings.qml"
            : "qrc:/qml/QGroundControl/AppSettings/GeneralSettings.qml"
        globals.commingFromRIDIndicator = false

        for (var i = 0; i < settingsPagesModel.count; i++) {
            var entry = settingsPagesModel.get(i)
            if (entry && entry.url === targetUrl) {
                _navigateTo(i, -1)
                break
            }
        }

        if (_selectedPageIndex === -1) {
            _navigateToFirstAvailablePage()
        }
    }

    Connections {
        target: rightPanel
        function onLoaded() {
            if (rightPanel.item && typeof rightPanel.item.pageTitle !== "undefined") {
                rightPanel.item.pageTitle = pageTitle.text
            }
            if (rightPanel.item && typeof rightPanel.item.sectionFilter !== "undefined") {
                rightPanel.item.sectionFilter = _selectedSectionIndex
            }
        }
    }

    SettingsPagesModel { id: settingsPagesModel }

    component Pill: Rectangle {
        height:         Math.round(44 * settingsView._k)
        radius:         height / 2
        color:          Theme.glassSheetBottom
        border.width:   1
        border.color:   Theme.glassEdge
    }

    // The map darkens towards the top, as under the Fly View toolbar
    Rectangle {
        width:      parent.width
        height:     Math.round(120 * settingsView._k)
        visible:    !!settingsView._map
        gradient: Gradient {
            GradientStop { position: 0.0;  color: Theme.toolbarScrimTop }
            GradientStop { position: 0.45; color: "#60070B0C" }
            GradientStop { position: 1.0;  color: "transparent" }
        }
    }

    //-- Header: back to flight, search, what the vehicle is doing now
    Item {
        id:             header
        x:              settingsView._edge
        y:              Math.round((settingsView._compact ? 8 : 14) * settingsView._k)
        width:          settingsView.width - x * 2
        height:         Math.round(44 * settingsView._k)

        Image {
            id:                     mark
            anchors.verticalCenter: parent.verticalCenter
            height:                 Math.round(30 * settingsView._k)
            width:                  Math.round(height * Theme.logoAspectRatio)
            sourceSize.height:      height * Screen.devicePixelRatio
            source:                 Theme.logoSource
            visible:                !settingsView._compact
            opacity:                markMouse.containsMouse ? 1.0 : 0.94

            Accessible.role:            Accessible.Button
            Accessible.name:            backText.text
            Accessible.onPressAction:   mainWindow.closeTool()

            // Same way back as the button next to it. Reaches to the window edge and up to that button.
            MouseArea {
                id:                 markMouse
                anchors.fill:       parent
                anchors.margins:    -Math.round(8 * settingsView._k)
                anchors.leftMargin: -header.x
                hoverEnabled:       !ScreenTools.isMobile
                cursorShape:        Qt.PointingHandCursor
                onClicked:          mainWindow.closeTool()
            }
        }

        Pill {
            id:             backPill
            objectName:     "toolbar_exitTool"
            x:              mark.visible ? mark.width + Math.round(16 * settingsView._k) : 0
            width:          backRow.implicitWidth + Math.round(36 * settingsView._k)
            color:          backMouse.containsMouse ? Theme.bgElevated : Theme.glassSheetBottom

            Accessible.role:    Accessible.Button
            Accessible.name:    backText.text

            Row {
                id:                 backRow
                anchors.centerIn:   parent
                spacing:            Math.round(9 * settingsView._k)

                QGCColoredImage {
                    anchors.verticalCenter: parent.verticalCenter
                    width:                  Math.round(18 * settingsView._k)
                    height:                 width
                    sourceSize.height:      height
                    source:                 "/InstrumentValueIcons/arrow-thin-left.svg"
                    color:                  Theme.textPrimary
                }
                Text {
                    id:                     backText
                    anchors.verticalCenter: parent.verticalCenter
                    text:                   globals.settingsOverFlyView ? qsTr("Fly") : qsTr("Plan")
                    color:                  Theme.textPrimary
                    font.family:            Theme.fontFamilyUi
                    font.pixelSize:         Math.round(14.5 * settingsView._k)
                    font.weight:            Font.Medium
                }
            }
            MouseArea {
                id:             backMouse
                anchors.fill:   parent
                hoverEnabled:   !ScreenTools.isMobile
                cursorShape:    Qt.PointingHandCursor
                onClicked:      mainWindow.closeTool()
            }
        }

        Pill {
            id:             searchPill
            x:              Math.max(backPill.x + backPill.width + settingsView._gap, pagePanel.x - header.x)
            width:          Math.min(pagePanel.x + pagePanel.width - header.x,
                                     statusPill.visible ? statusPill.x - settingsView._gap : header.width) - x
            border.color:   searchField.activeFocus ? Theme.telemetryAccent : Theme.glassEdge

            QGCColoredImage {
                x:                      Math.round(16 * settingsView._k)
                anchors.verticalCenter: parent.verticalCenter
                width:                  Math.round(18 * settingsView._k)
                height:                 width
                sourceSize.height:      height
                source:                 "/InstrumentValueIcons/search.svg"
                color:                  Theme.textOnGlass
            }
            QGCTextField {
                id:                     searchField
                objectName:             "settings_searchField"
                anchors.fill:           parent
                leftPadding:            Math.round(44 * settingsView._k)
                rightPadding:           Math.round(40 * settingsView._k)
                verticalAlignment:      TextInput.AlignVCenter
                placeholderText:        qsTr("Search settings...")
                placeholderTextColor:   Theme.textOnGlassQuiet
                color:                  Theme.textPrimary
                selectionColor:         Theme.brandPrimary
                selectedTextColor:      Theme.textPrimary
                font.family:            Theme.fontFamilyUi
                font.pointSize:         ScreenTools.defaultFontPointSize * 1.28
                background:             Item { }
                onTextChanged:          settingsView._searchQuery = text
                Keys.onEscapePressed:   text = ""
            }
            QGCColoredImage {
                anchors.right:          parent.right
                anchors.rightMargin:    Math.round(14 * settingsView._k)
                anchors.verticalCenter: parent.verticalCenter
                width:                  Math.round(16 * settingsView._k)
                height:                 width
                sourceSize.height:      height
                source:                 "/InstrumentValueIcons/close.svg"
                color:                  Theme.textOnGlass
                visible:                searchField.text !== ""

                MouseArea {
                    anchors.fill:       parent
                    anchors.margins:    -Math.round(12 * settingsView._k)
                    onClicked:          searchField.text = ""
                }
            }
        }

        // Next to the page the HUD shows the numbers; without it they are here
        Pill {
            id:             statusPill
            anchors.right:  parent.right
            visible:        !!settingsView._vehicle
            width:          statusRow.implicitWidth + Math.round(38 * settingsView._k)

            Row {
                id:                 statusRow
                anchors.centerIn:   parent
                spacing:            Math.round(16 * settingsView._k)

                component StatusText: Text {
                    color:          Theme.textPrimary
                    font.family:    Theme.fontFamilyUi
                    font.pixelSize: Math.round(15 * settingsView._k)
                    font.weight:    Font.Medium
                }

                // On the ground the last mode (often RTL) would read as if the vehicle still flew
                readonly property bool _linkLost: !!settingsView._vehicle && settingsView._vehicle.vehicleLinkManager.communicationLost
                readonly property bool _flying: !!settingsView._vehicle && settingsView._vehicle.flying

                StatusText {
                    visible:        !statusRow._flying || statusRow._linkLost
                    text:           statusRow._linkLost ? qsTr("Comms Lost") : settingsView._vehicle && settingsView._vehicle.armed ? qsTr("Armed") : qsTr("Disarmed")
                    color:          statusRow._linkLost ? Theme.danger : settingsView._vehicle && settingsView._vehicle.armed ? Theme.warning : Theme.textPrimary
                    font.weight:    Font.DemiBold
                }
                StatusText {
                    text:           settingsView._vehicle ? qsTranslate("FlightModeName", settingsView._vehicle.flightMode) : ""
                    color:          statusRow._flying && !statusRow._linkLost ? Theme.telemetryAccent : Theme.textOnGlassQuiet
                    font.weight:    statusRow._flying ? Font.DemiBold : Font.Medium
                }
                StatusText {
                    visible:        !settingsView._split && statusRow._flying
                    text:           visible ? settingsView._vehicle.altitudeRelative.valueString + " " + settingsView._vehicle.altitudeRelative.units : ""
                }
                StatusText {
                    visible:        !settingsView._split && !settingsView._compact && statusRow._flying
                    text:           visible ? settingsView._vehicle.groundSpeed.valueString + " " + settingsView._vehicle.groundSpeed.units : ""
                }
            }
        }
    }

    //-- Pages
    Item {
        id:     navPanel
        x:      settingsView._edge
        y:      header.y + header.height + settingsView._gap
        width:  settingsView._navWidth
        height: settingsView.height - y - settingsView._edge

        GlassPanel {
            anchors.fill:   parent
            source:         settingsView._map
            live:           !!settingsView._map
            sheet:          true
            cornerRadius:   Math.round(24 * settingsView._k)
            trackedItems:   [navPanel]
        }

        QGCFlickable {
            id:                 buttonList
            objectName:         "settings_buttonList"
            anchors.fill:       parent
            anchors.margins:    Math.round(10 * settingsView._k)
            contentHeight:      navColumn.height
            flickableDirection: Flickable.VerticalFlick
            clip:               true

            Column {
                id:     navColumn
                width:  buttonList.width

                Repeater {
                    model: settingsView._groups.length + 1

                    Column {
                        id:     groupColumn
                        width:  navColumn.width
                        visible: pageRepeater.shownCount > 0

                        required property int index

                        Text {
                            objectName:         "settingsGroupTitle_" + groupColumn.index
                            width:              parent.width
                            height:             Math.round(30 * settingsView._k)
                            leftPadding:        Math.round(12 * settingsView._k)
                            verticalAlignment:  Text.AlignVCenter
                            text:               groupColumn.index < settingsView._groups.length ? settingsView._groups[groupColumn.index].title : qsTr("Other")
                            color:              Theme.textOnGlassQuiet
                            font.family:        Theme.fontFamilyUi
                            font.pixelSize:     Math.round(12.5 * settingsView._k)
                            font.weight:        Font.Medium
                        }

                        Repeater {
                            id:     pageRepeater
                            model:  settingsView._groupPages(groupColumn.index)

                            readonly property int shownCount: {
                                void settingsView._searchQuery
                                return settingsView._groupPages(groupColumn.index).filter(function(page) {
                                    return settingsView._pageAvailable(settingsPagesModel.get(page)) && settingsView._pageMatchesSearch(page)
                                }).length
                            }

                            Column {
                                id:         pageColumn
                                width:      groupColumn.width
                                visible:    available && settingsView._pageMatchesSearch(page)

                                required property int modelData
                                readonly property int  page:        modelData
                                readonly property var  entry:       settingsPagesModel.get(page)
                                readonly property bool available:   settingsView._pageAvailable(entry)
                                readonly property bool searching:   settingsView._searchQuery.trim() !== ""
                                readonly property bool selected:    settingsView._selectedPageIndex === page
                                readonly property int  changed:     settingsView._changedCount(page)
                                readonly property var  sections:    searching ? settingsView._pageSections(entry).filter(section => section.visible) : []

                                /// The section opened from the search can disappear while it is open (video source switched off)
                                readonly property bool sectionGone: selected && available && settingsView._selectedSectionIndex !== -1
                                                                    && !settingsView._sectionAvailable(settingsView._pageSections(entry), settingsView._selectedSectionIndex)

                                onSectionGoneChanged: {
                                    if (sectionGone) {
                                        Qt.callLater(settingsView._navigateTo, page, -1)
                                    }
                                }

                                onAvailableChanged: {
                                    if (selected && !available) {
                                        settingsView._navigateToFirstAvailablePage()
                                    }
                                }

                                AbstractButton {
                                    id:             pageButton
                                    objectName:     "settingsButton_" + pageColumn.entry.nameKey
                                    width:          parent.width
                                    height:         Math.round((settingsView._compact ? 44 : 40) * settingsView._k)
                                    hoverEnabled:   !ScreenTools.isMobile
                                    focusPolicy:    Qt.TabFocus
                                    checked:        pageColumn.selected && settingsView._selectedSectionIndex === -1
                                    Accessible.name: pageColumn.entry.name
                                    onClicked: {
                                        if (mainWindow.allowViewSwitch()) {
                                            settingsView._navigateTo(pageColumn.page, -1)
                                        }
                                    }

                                    background: Rectangle {
                                        radius:         Math.round(13 * settingsView._k)
                                        color:          pageColumn.selected ? "#29FFFFFF" : pageButton.hovered ? "#12FFFFFF" : "transparent"
                                        border.width:   pageButton.visualFocus ? 1 : 0
                                        border.color:   Theme.telemetryAccent
                                    }
                                    contentItem: Item {
                                        QGCColoredImage {
                                            id:                     pageIcon
                                            x:                      Math.round(12 * settingsView._k)
                                            anchors.verticalCenter: parent.verticalCenter
                                            width:                  Math.round(18 * settingsView._k)
                                            height:                 width
                                            sourceSize.height:      height
                                            source:                 pageColumn.entry.iconUrl
                                            color:                  pageColumn.selected ? Theme.telemetryAccent : Theme.textPrimary
                                        }
                                        Text {
                                            anchors.left:           pageIcon.right
                                            anchors.leftMargin:     Math.round(12 * settingsView._k)
                                            anchors.right:          changedDot.visible ? changedDot.left : parent.right
                                            anchors.rightMargin:    Math.round(8 * settingsView._k)
                                            anchors.verticalCenter: parent.verticalCenter
                                            text:                   pageColumn.entry.name
                                            elide:                  Text.ElideRight
                                            color:                  Theme.textPrimary
                                            font.family:            Theme.fontFamilyUi
                                            font.pixelSize:         Math.round(14.5 * settingsView._k)
                                            font.weight:            pageColumn.selected ? Font.DemiBold : Font.Normal
                                        }
                                        Rectangle {
                                            id:                     changedDot
                                            anchors.right:          parent.right
                                            anchors.rightMargin:    Math.round(10 * settingsView._k)
                                            anchors.verticalCenter: parent.verticalCenter
                                            height:                 Math.round(20 * settingsView._k)
                                            width:                  Math.max(height, changedText.implicitWidth + Math.round(12 * settingsView._k))
                                            radius:                 height / 2
                                            color:                  "#2958D8CE"
                                            visible:                pageColumn.changed > 0

                                            Text {
                                                id:                 changedText
                                                anchors.centerIn:   parent
                                                text:               pageColumn.changed
                                                color:              Theme.telemetryAccent
                                                font.family:        Theme.fontFamilyUi
                                                font.pixelSize:     Math.round(12.5 * settingsView._k)
                                                font.weight:        Font.DemiBold
                                            }
                                        }
                                    }
                                }

                                // Sections that match the search
                                Repeater {
                                    model: pageColumn.sections

                                    AbstractButton {
                                        id:             sectionButton
                                        required property var modelData
                                        readonly property int  sectionIndex: modelData.index
                                        readonly property bool current: pageColumn.selected && settingsView._selectedSectionIndex === modelData.index

                                        width:          pageColumn.width
                                        height:         Math.round(36 * settingsView._k)
                                        hoverEnabled:   !ScreenTools.isMobile
                                        focusPolicy:    Qt.TabFocus
                                        visible:        settingsView._matchingSections(pageColumn.page).indexOf(modelData.index) !== -1
                                        onClicked: {
                                            if (mainWindow.allowViewSwitch()) {
                                                settingsView._navigateTo(pageColumn.page, modelData.index)
                                            }
                                        }

                                        background: Rectangle {
                                            radius: Math.round(12 * settingsView._k)
                                            color:  sectionButton.current ? "#29FFFFFF" : sectionButton.hovered ? "#12FFFFFF" : "transparent"
                                        }
                                        contentItem: Text {
                                            leftPadding:        Math.round(42 * settingsView._k)
                                            verticalAlignment:  Text.AlignVCenter
                                            text:               sectionButton.modelData.name
                                            elide:              Text.ElideRight
                                            color:              sectionButton.current ? Theme.telemetryAccent : Theme.textOnGlass
                                            font.family:        Theme.fontFamilyUi
                                            font.pixelSize:     Math.round(13.5 * settingsView._k)
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    //-- The page
    Item {
        id:     pagePanel
        x:      navPanel.x + navPanel.width + settingsView._gap
        y:      navPanel.y
        width:  settingsView._split ? Math.min(Math.round(720 * settingsView._k), settingsView.width - x - settingsView._flightWidth)
                                    : settingsView.width - x - settingsView._edge
        height: navPanel.height

        readonly property int pad: Math.round((settingsView._compact ? 18 : 28) * settingsView._k)
        readonly property int changed: settingsView._changedCount(settingsView._selectedPageIndex)

        GlassPanel {
            anchors.fill:   parent
            source:         settingsView._map
            live:           !!settingsView._map
            sheet:          true
            cornerRadius:   Math.round(24 * settingsView._k)
            trackedItems:   [pagePanel]
        }

        Text {
            id:                 pageTitle
            x:                  pagePanel.pad
            y:                  Math.round((settingsView._compact ? 8 : 14) * settingsView._k)
            height:             Math.round(44 * settingsView._k)
            verticalAlignment:  Text.AlignVCenter
            text:               settingsView._selectedPageIndex >= 0 ? settingsPagesModel.get(settingsView._selectedPageIndex).name : ""
            color:              Theme.textPrimary
            font.family:        Theme.fontFamilyUi
            font.pixelSize:     Math.round(22 * settingsView._k)
            font.weight:        Font.DemiBold
        }

        AbstractButton {
            id:                 changedFilter
            anchors.right:      parent.right
            anchors.rightMargin: pagePanel.pad
            anchors.verticalCenter: pageTitle.verticalCenter
            height:             Math.round(36 * settingsView._k)
            width:              filterText.implicitWidth + Math.round(28 * settingsView._k)
            visible:            pagePanel.changed > 0 || Theme.settingsOnlyChanged
            hoverEnabled:       !ScreenTools.isMobile
            focusPolicy:        Qt.TabFocus
            onClicked:          Theme.settingsOnlyChanged = !Theme.settingsOnlyChanged

            background: Rectangle {
                radius:         Math.round(12 * settingsView._k)
                color:          Theme.settingsOnlyChanged ? Theme.brandPrimary : changedFilter.hovered ? "#3858D8CE" : "#2458D8CE"
                border.width:   changedFilter.visualFocus ? 1 : 0
                border.color:   Theme.telemetryAccent
            }
            contentItem: Text {
                id:                     filterText
                text:                   Theme.settingsOnlyChanged ? qsTr("Show all") : qsTr("Only changed") + " \u00B7 " + pagePanel.changed
                color:                  Theme.settingsOnlyChanged ? Theme.textPrimary : Theme.telemetryAccent
                font.family:            Theme.fontFamilyUi
                font.pixelSize:         Math.round(13.5 * settingsView._k)
                font.weight:            Font.Medium
                horizontalAlignment:    Text.AlignHCenter
                verticalAlignment:      Text.AlignVCenter
            }
        }

        Loader {
            id:                     rightPanel
            objectName:             "settings_rightPanel"
            anchors.fill:           parent
            anchors.leftMargin:     pagePanel.pad
            anchors.rightMargin:    pagePanel.pad
            anchors.topMargin:      pageTitle.y + pageTitle.height + Math.round(8 * settingsView._k)
            anchors.bottomMargin:   Math.round(14 * settingsView._k)
        }
    }
}
