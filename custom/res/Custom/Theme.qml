pragma Singleton
import QtQuick
import QtCore

/// DroneHub design tokens — ერთადერთი წყარო ფერებისა და spacing-ისთვის.
/// Item root — QtObject-ს default property არ აქვს; Settings შვილი მხოლოდ Item-ში.
Item {
    id: theme

    Settings {
        id: _flyViewUi
        category: "DroneHub/FlyView"
        property bool flyToolStripExpanded:     true
        property bool flyCameraPanelExpanded:   true
        property bool flyEngineerPanelExpanded: false
    }

    /// Brand mark of Amirant, as in the app icon (tools/make-brand-icons.py).
    readonly property string logoSource:           "qrc:/custom/img/amirant-mark-white.svg"
    readonly property real   logoAspectRatio:      290 / 265   // viewBox of the mark
    readonly property string videoPlaceholderLogo: "qrc:/custom/img/amirant-mark-white.svg"
    /// Teal of the brand mark; only for brand artwork companions (video placeholder dots).
    readonly property color  brandLogoAccent:      "#20B2AA"
    readonly property string appName:       "AMIRANT"

    /// Fly View მარცხენა tool strip — ლოგოზე დაჭერით იკეცება/იშლება (persisted).
    property alias flyToolStripExpanded:     _flyViewUi.flyToolStripExpanded

    /// Right edge of the open tool strip in window coordinates, 0 while it is closed. Set by FlyViewWidgetLayer.
    property real flyToolStripRight: 0

    /// Fly View მარჯვენა კამერის პანელი — ზედა პანელის კამერის ხატულაზე დაჭერით (persisted).
    property alias flyCameraPanelExpanded:   _flyViewUi.flyCameraPanelExpanded

    /// Fly View engineer panel on the right edge (motors, power, EKF, vibration, link; persisted).
    /// It shares that edge with the camera panel, so opening one closes the other.
    property alias flyEngineerPanelExpanded: _flyViewUi.flyEngineerPanelExpanded

    function toggleCameraPanel() {
        const open = !flyCameraPanelExpanded
        if (open) {
            flyEngineerPanelExpanded = false
        }
        flyCameraPanelExpanded = open
    }

    function toggleEngineerPanel() {
        const open = !flyEngineerPanelExpanded
        if (open) {
            flyCameraPanelExpanded = false
        }
        flyEngineerPanelExpanded = open
    }


    readonly property color brandPrimary:   "#0F7F79"   // brand teal, darkened until white text on it reaches 4.5:1
    readonly property color brandAccent:    "#30D158"
    readonly property color warning:        "#FF9F0A"
    readonly property color danger:         "#FF453A"
    readonly property color telemetryAccent: "#58D8CE"   // targets, selection, focus — never a measured value

    readonly property color bgBase:         "#0E1416"
    readonly property color bgSurface:      "#161E20"
    readonly property color bgElevated:     "#263032"
    readonly property color divider:        "#2F3A3D"

    readonly property color hudGlass:           "#28000000"
    readonly property color hudGlassStrong:   "#D9151820"   // telemetry card over map — readable scrim
    readonly property color hudMetricPlate:   "#C8151820"   // compact HUD metric cells (Altitude/Speed/Battery/Sats)
    readonly property color instrumentGlass:    "#18000000"
    readonly property color toolbarGlass:     "#D1161E20"
    /// Fly View toolbar: the map darkens towards the top edge instead of ending at a bar.
    readonly property color toolbarScrimTop:    "#DC070B0C"
    readonly property color toolbarScrimMid:    "#A8070B0C"
    readonly property color glassPill:          "#8C0E1416"
    readonly property color glassEdge:          "#40FFFFFF"
    /// Panel glass over the map. Satellite tiles are dark enough for a light tint; street maps
    /// are near-white, so the tint closes there to keep secondary text at ≥ 4.5:1.
    /// Top and bottom of the panel tint: the HUD's glass (FlyViewCustomLayer _t.glassTintTop/Bottom).
    /// A light tint lets the blurred map carry the colour; the denser pair is for street maps.
    readonly property color glassPanelTopDark:      "#380E1416"
    readonly property color glassPanelBottomDark:   "#780B1012"
    readonly property color glassPanelTopLight:     "#A80E1416"
    readonly property color glassPanelBottomLight:  "#C80B1012"
    readonly property color glassPanelEdge:         "#1FFFFFFF"
    readonly property color glassSheen:             "#1FFFFFFF"
    readonly property color textOnGlassStrong:      "#F2FFFFFF"
    /// Labels on glass (white at 80 %), and quieter detail text (74 %)
    readonly property color textOnGlass:            "#CCFFFFFF"
    readonly property color textOnGlassQuiet:       "#BDFFFFFF"
    /// Latin text and digits in Barlow; Georgian letters fall back to Noto Sans Georgian
    /// (CustomPlugin::_registerFonts sets that substitution)
    readonly property string fontFamilyUi:          fontFamilyNumeric
    /// Large text plates (settings): dense enough to read a page of text over any map
    readonly property color glassSheetTop:          "#A80E1416"
    readonly property color glassSheetBottom:       "#CC0B1012"
    readonly property color glassSheetTopLight:     "#D60E1416"
    readonly property color glassSheetBottomLight:  "#E60B1012"
    /// Input controls on glass
    readonly property color fieldFill:              "#17FFFFFF"
    readonly property color fieldHover:             "#26FFFFFF"
    readonly property color fieldEdge:              "#1FFFFFFF"
    readonly property color rowDivider:             "#1AFFFFFF"
    /// The chosen one of several: white, because it is what the vehicle has. Teal is for what was changed.
    readonly property color selectedFill:           "#38FFFFFF"
    readonly property color segmentHover:           "#14FFFFFF"
    readonly property color navSelectedFill:        "#29FFFFFF"
    /// Switch: on is a filled track, off an empty one
    readonly property color switchOnFill:           "#66FFFFFF"
    /// Edge of a switch or a flag that is off: it has to be seen as a button in the sun
    readonly property color switchOffEdge:          "#66FFFFFF"
    /// "now ..." chip of a change that waits, and the same while hovered
    readonly property color accentWash:             "#2458D8CE"
    readonly property color accentWashStrong:       "#3858D8CE"
    /// What runs across a button while it is held
    readonly property color holdFill:               "#66FFFFFF"
    // The safe end of a threshold scale, from quiet to strong
    readonly property color scaleFill:              "#99FFFFFF"
    readonly property color scaleFillStrong:        "#B8FFFFFF"
    readonly property color scaleTick:              "#80FFFFFF"
    /// Bar of the changes that wait: opaque, the page scrolls under it
    readonly property color stagedBarFill:          "#162022"
    readonly property color knobFill:               "#0B1719"
    /// Card that opens a page
    readonly property color cardFill:               "#12FFFFFF"
    /// Drawing of a frame: arms and edges, and the area a propeller sweeps
    readonly property color frameLine:              "#CCFFFFFF"
    readonly property color frameDisc:              "#1AFFFFFF"
    /// Settings pages: show only the values that differ from their defaults
    property bool settingsOnlyChanged:              false
    /// Visible StagedBars; without one, MainWindow shows a reminder of unwritten changes
    property int  stagedBars:                       0
    /// Room that the visible StagedBar of a tuning page takes at its bottom, 0 without changes
    property real stagedBarHeight:                  0
    /// Settings page too narrow for a row: the control goes under its name (phones)
    property bool settingsNarrow:                   false
    /// Unfilled part of a meter or ring
    readonly property color meterTrack:             "#2EFFFFFF"
    readonly property color chromeGlass:      Qt.rgba(0.07, 0.10, 0.11, 0.82)
    readonly property color hudBorder:              "#55FFFFFF"
    readonly property color instrumentBorder:       "#66FFFFFF"
    readonly property color hudControlActive:       "#6620B2AA"
    readonly property color hudControlBorder:       "#8820B2AA"
    readonly property color hudMetricBackground:    "#FF1E2530"

    /// Toast / modal / drop-panel glass (QGCPopupDialog, DropPanel, vehicle alerts).
    readonly property color toastFill:          Qt.rgba(0.07, 0.10, 0.11, 0.94)
    readonly property string toastFillHex:      "#F0121A1C"
    readonly property color toastBorder:        hudBorder
    readonly property color toastDivider:       "#33FFFFFF"
    readonly property real  toastRadius:        radiusLg
    readonly property color toastDangerFill:      Qt.rgba(0.14, 0.08, 0.09, 0.94)
    readonly property color toastDangerBorder:  "#88FF453A"

    /// Slide-to-confirm track + circular action buttons.
    readonly property color sliderTrackFill:    "#442A323F"
    readonly property color sliderTrackBorder:  "#44FFFFFF"
    readonly property color sliderThumbBorder:  Qt.rgba(1, 1, 1, 0.25)

    readonly property color textPrimary:    "#FFFFFF"
    readonly property color textSecondary:  "#E0E6E8"
    readonly property color textDisabled:   "#9AA6B8"

    readonly property real  radiusSm:       6
    readonly property real  radiusMd:       12
    readonly property real  radiusLg:       18
    /// Controls of the settings and setup pages. At a text height of 16 px: multiply by the _k of the item.
    readonly property real  radiusChip:      8
    readonly property real  radiusSegment:  10
    readonly property real  radiusControl:  13
    readonly property real  radiusPrimary:  15
    readonly property real  radiusCard:     16
    readonly property real  radiusStagedBar: 24
    readonly property real  controlHeight:  40
    readonly property real  writeHeight:    44
    /// What lights up under the pointer, ms
    readonly property int   motionHover:    150
    readonly property real  spacingUnit:    8

    /// Open/collapse duration shared by every Fly View panel (ms).
    readonly property int   motionPanel:    200

    /// Metric plates of the expanded card — validated for Georgian labels (არ შემცირდეს re-test-ის გარეშე).
    readonly property real hudMetricCellWidthEm:       12.5  // × ScreenTools.defaultFontPixelWidth
    readonly property real hudExpandedMaxWidthEm:      58    // × defaultFontPixelWidth

    readonly property string fontFamily:        "Noto Sans Georgian"
    /// Digits and units. Labels stay in fontFamily: Barlow has no Georgian glyphs.
    readonly property string fontFamilyNumeric: "Barlow"
    readonly property real  fontH1:         24
    readonly property real  fontHero:       24
    readonly property real  fontBody:       17
    readonly property real  fontCaption:    13
    readonly property real  fontMicro:      12

    readonly property string emptyValue:    "—"

    /// True for an item on a page of Application Settings (SettingsPage.flatSettingsGroups)
    function inSettingsPage(item) {
        for (let ancestor = item; ancestor; ancestor = ancestor.parent) {
            if (ancestor.flatSettingsGroups === true) {
                return true
            }
        }
        return false
    }
}
