import QtQuick
import QtQuick.Effects

/// Frosted glass for Fly View panels outside the HUD layer: a blurred live snapshot of
/// `source` (the map) under this item, a tint, a hairline edge and a top sheen.
/// Fill the panel with it at z: -1. FlyViewCustomLayer keeps its own copy (GlassBackdrop),
/// because that layer must not import this module.
Item {
    id: glass

    /// Item to blur, normally the map. Null or `live: false` gives the plain fallback tint.
    property Item  source:          null
    property bool  live:            false
    /// true over satellite imagery, false over a light street map (a denser tint there)
    property bool  darkSource:      true
    property real  cornerRadius:    Theme.radiusLg
    /// Denser tint for plates that carry a page of text
    property bool  sheet:           false
    /// Items whose geometry moves this plate. mapToItem() is not reactive, so the snapshot
    /// rectangle re-reads their position and size.
    property var   trackedItems:    []

    readonly property bool _lightMap: !darkSource || (!!source && source.isSatelliteMap === false)
    readonly property bool _live:   live && !!source && visible && width > 0 && height > 0
    /// Pixels sampled outside the plate so the blur kernel never reads empty texture.
    readonly property real _pad:    24

    ShaderEffectSource {
        id:         glassSrc
        x:          -glass._pad
        y:          -glass._pad
        width:      glass.width + glass._pad * 2
        height:     glass.height + glass._pad * 2
        visible:    false
        hideSource: false
        live:       glass._live
        sourceItem: glass._live ? glass.source : null
        sourceRect: {
            for (const item of glass.trackedItems) {
                if (item) {
                    void(item.x); void(item.y); void(item.width); void(item.height)
                }
            }
            void(glass.x); void(glass.y); void(glass.width); void(glass.height)
            if (!glass._live) {
                return Qt.rect(0, 0, 0, 0)
            }
            const p = glass.mapToItem(glass.source, 0, 0)
            return Qt.rect(p.x - glass._pad, p.y - glass._pad, width, height)
        }
    }

    Item {
        id:             glassMask
        x:              glassSrc.x
        y:              glassSrc.y
        width:          glassSrc.width
        height:         glassSrc.height
        visible:        false
        // Constant: MultiEffect takes the mask's texture when it is assigned
        layer.enabled:  true

        Rectangle {
            x:              glass._pad
            y:              glass._pad
            width:          glass.width
            height:         glass.height
            radius:         glass.cornerRadius
            antialiasing:   true
        }
    }

    MultiEffect {
        x:                  glassSrc.x
        y:                  glassSrc.y
        width:              glassSrc.width
        height:             glassSrc.height
        visible:            glass._live
        source:             glassSrc
        autoPaddingEnabled: false
        blurEnabled:        true
        blur:               1.0
        // Same blur as the HUD's glass, so the two read as one material
        blurMax:            32
        blurMultiplier:     0.5
        saturation:         0.25
        brightness:         glass.darkSource ? -0.20 : -0.10
        maskEnabled:        true
        maskSource:         glassMask
        maskThresholdMin:   0.5
        maskSpreadAtMin:    1.0
    }

    // Tint: lighter at the top, like the HUD
    Rectangle {
        anchors.fill:   parent
        radius:         glass.cornerRadius
        antialiasing:   true
        gradient: Gradient {
            GradientStop { position: 0.0; color: !glass._live ? Theme.hudGlassStrong
                                                 : glass.sheet ? (glass._lightMap ? Theme.glassSheetTopLight : Theme.glassSheetTop)
                                                 : glass.darkSource ? Theme.glassPanelTopDark : Theme.glassPanelTopLight }
            GradientStop { position: 1.0; color: !glass._live ? Theme.hudGlassStrong
                                                 : glass.sheet ? (glass._lightMap ? Theme.glassSheetBottomLight : Theme.glassSheetBottom)
                                                 : glass.darkSource ? Theme.glassPanelBottomDark : Theme.glassPanelBottomLight }
        }
    }

    // Hairline edge and a brighter top lip
    Rectangle {
        anchors.fill:   parent
        radius:         glass.cornerRadius
        color:          "transparent"
        border.width:   1
        border.color:   Theme.glassPanelEdge
        antialiasing:   true
    }
    Rectangle {
        anchors.fill:       parent
        anchors.margins:    1
        radius:             Math.max(0, glass.cornerRadius - 1)
        antialiasing:       true
        gradient: Gradient {
            GradientStop { position: 0.0;  color: Theme.glassSheen }
            GradientStop { position: 0.06; color: "transparent" }
        }
    }
}
