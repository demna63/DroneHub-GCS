/****************************************************************************
 * DroneHub GCS — left tool strip: glass rail with an icon and its name per button (5.1 structure kept).
 ****************************************************************************/

import QtQuick
import QtQuick.Controls

import QGroundControl
import QGroundControl.Controls

import Custom

Item {
    id:         _root
    width:      Math.round(showLabels ? Math.max(58 * _k, Math.min(92 * _k, _widestLabel + 24 * _k)) : 58 * _k)
    height:     Math.min(maxHeight, toolStripColumn.height + (flickable.anchors.margins * 2))

    readonly property real _k:          ScreenTools.defaultFontPixelHeight / 16
    /// Names need the room of a desktop window; a short one keeps the icons alone (name on hover or long press)
    readonly property int  _shown: {
        let count = 0
        for (let i = 0; i < repeater.count; i++) {
            if (model[i] && model[i].visible) {
                count++
            }
        }
        return count
    }
    /// Hidden buttons count too, so the strip keeps its width when a vehicle connects
    readonly property real _widestLabel: {
        let widest = 0
        for (const button of toolStripColumn.children) {
            widest = Math.max(widest, button.labelWidth ?? 0)
        }
        return widest
    }
    readonly property bool showLabels:  !ScreenTools.isMobile && !ScreenTools.isFakeMobile
                                        && maxHeight >= _shown * Math.round(59 * _k) + Math.round(16 * _k)

    property alias  model:              repeater.model
    property real   maxHeight           ///< Maximum height for control, determines whether text is hidden to make control shorter
    property var    fontSize:           ScreenTools.defaultFontPointSize

    property var _dropPanel: dropPanel

    function simulateClick(buttonIndex) {
        var button = toolStripColumn.children[buttonIndex]
        if (button.checkable) {
            button.checked = !button.checked
        }
        button.clicked()
    }

    signal dropped(int index)

    GlassPanel {
        anchors.fill:   parent
        source:         globals.settingsGlassSource
        live:           !!globals.settingsGlassSource
        sheet:          _root.showLabels   // small text needs the denser tint
        darkSource:     !source || source.isSatelliteMap !== false
        cornerRadius:   Math.round((_root.showLabels ? 24 : 18) * _root._k)
        trackedItems:   [_root, _root.parent]
    }

    DeadMouseArea {
        anchors.fill: parent
    }

    QGCFlickable {
        id:                 flickable
        anchors.margins:    Math.round((_root.showLabels ? 5 : 6) * _root._k)
        anchors.fill:       parent
        contentHeight:      toolStripColumn.height
        flickableDirection: Flickable.VerticalFlick
        clip:               true

        Column {
            id:             toolStripColumn
            anchors.left:   parent.left
            anchors.right:  parent.right
            spacing:        Math.round(3 * _root._k)

            Repeater {
                id: repeater

                ToolStripHoverButton {
                    id:                 buttonTemplate
                    anchors.left:       toolStripColumn.left
                    anchors.right:      toolStripColumn.right
                    height:             _root.showLabels ? Math.round(56 * _root._k) : width
                    showLabel:          _root.showLabels
                    startsGroup: {
                        const group = modelData.stripGroup
                        if (group === undefined) {
                            return false
                        }
                        for (let i = index - 1; i >= 0; i--) {
                            if (_root.model[i].visible) {
                                return _root.model[i].stripGroup !== group
                            }
                        }
                        return false
                    }
                    fontPointSize:      _root.fontSize
                    toolStripAction:    modelData
                    dropPanel:          _dropPanel
                    onDropped: (index) => _root.dropped(index)

                    onCheckedChanged: {
                        // We deal with exclusive check state manually since usinug autoExclusive caused all sorts of crazt problems
                        if (checked) {
                            for (var i=0; i<repeater.count; i++) {
                                if (i != index) {
                                    var button = repeater.itemAt(i)
                                    if (button.checked) {
                                        button.checked = false
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    ToolStripDropPanel {
        id:         dropPanel
        toolStrip:  _root
    }
}
