/****************************************************************************
 * DroneHub GCS — Fly View tool strip button (icon-first, glass highlight; 5.1 structure kept).
 ****************************************************************************/

import QtQuick
import QtQuick.Controls

import QGroundControl
import QGroundControl.Controls

import Custom

Button {
    id:             control
    objectName:     toolStripAction ? toolStripAction.objectName : ""
    width:          Math.round(60 * _k)
    height:         width
    padding:        0
    hoverEnabled:   !ScreenTools.isMobile
    enabled:        toolStripAction ? toolStripAction.enabled : true
    visible:        toolStripAction ? toolStripAction.visible : true
    opacity:        enabled ? 1.0 : 0.3
    imageSource:    (toolStripAction && modelData) ? (toolStripAction.showAlternateIcon ? modelData.alternateIconSource : modelData.iconSource) : ""
    text:           toolStripAction ? toolStripAction.text : ""
    checked:        toolStripAction ? toolStripAction.checked : false
    checkable:      toolStripAction ? (toolStripAction.dropPanelComponent || (modelData && modelData.checkable)) : false

    // A screen reader says the name that is on the screen; the full one is the description
    Accessible.name:        innerText.text
    Accessible.description: text !== innerText.text ? text : ""

    property var    toolStripAction:    undefined
    property var    dropPanel:          undefined
    property alias  radius:             buttonBkRect.radius
    property real   fontPointSize:      0     // kept for callers; the size follows the rail
    /// Name under the icon; without it the name comes on hover or a long press
    property bool   showLabel:          false
    property bool   startsGroup:        false
    property alias  imageSource:        innerImage.source
    property alias  contentWidth:       innerText.contentWidth
    /// Room that the name needs at its normal size
    readonly property real labelWidth:  labelMetrics.advanceWidth

    readonly property real _k: ScreenTools.defaultFontPixelHeight / 16

    TextMetrics {
        id:     labelMetrics
        font:   innerText.font
        text:   innerText.text
    }

    property color _currentContentColor:  (checked || pressed || hovered) ? Theme.textPrimary : Theme.textOnGlassStrong
    property color _currentContentColorSecondary:  _currentContentColor

    signal dropped(int index)

    // Icon-only buttons: hover shows the name on desktop; on touch screens (no hover)
    // press-and-hold shows it instead. A connected pressAndHold suppresses clicked, so
    // a long press reveals the label without switching views.
    property bool _labelHint: false

    ToolTip.visible: (hovered || _labelHint) && control.text !== "" && (!showLabel || innerText.truncated)
    ToolTip.text: control.text
    ToolTip.delay: _labelHint ? 0 : 400

    onPressAndHold: {
        _labelHint = true
        labelHintTimer.restart()
    }

    Timer {
        id:         labelHintTimer
        interval:   1500
        onTriggered: control._labelHint = false
    }

    // Icon-only buttons carry no visible label — expose name/role to assistive tech.
    Accessible.role:        Accessible.Button
    Accessible.name:        control.text
    Accessible.description: control.text
    Accessible.checkable:   control.checkable
    Accessible.checked:     control.checked
    Accessible.onPressAction: control.clicked()

    onCheckedChanged: { if (toolStripAction) toolStripAction.checked = checked }

    onClicked: {
        if (mainWindow.allowViewSwitch()) {
            dropPanel.hide()
            if (!toolStripAction.dropPanelComponent) {
                toolStripAction.triggered(this)
            } else if (checked) {
                var panelEdgeTopPoint = mapToItem(_root, width, 0)
                dropPanel.show(panelEdgeTopPoint, toolStripAction.dropPanelComponent, this)
                checked = true
                control.dropped(index)
            }
        } else if (checkable) {
            checked = !checked
        }
    }

    QGCPalette { id: qgcPal; colorGroupEnabled: control.enabled }

    // Hairline between groups of buttons (views, flight commands, tools)
    Rectangle {
        visible:    control.startsGroup
        x:          Math.round(control.width * 0.18)
        y:          -Math.round(2 * control._k)
        width:      control.width - x * 2
        height:     1
        color:      Theme.fieldEdge
    }

    // Something on the page behind this button waits for the pilot
    Rectangle {
        visible:    !!control.toolStripAction && control.toolStripAction.stripDot === true
        x:          Math.round(control.width * 0.70)
        y:          Math.round(control.height * 0.12)
        z:          1
        width:      Math.round(9 * control._k)
        height:     width
        radius:     width / 2
        color:      Theme.warning
    }

    contentItem: Item {
        id: contentLayoutItem

        Column {
            anchors.centerIn:   parent
            width:              parent.width
            spacing:            Math.round(5 * control._k)

            Item {
                anchors.horizontalCenter:   parent.horizontalCenter
                width:                      Math.round((control.showLabel ? 22 : 24) * control._k)
                height:                     width
                visible:                    control.imageSource != ""

                Image {
                    anchors.fill:       parent
                    mipmap:             true
                    fillMode:           Image.PreserveAspectFit
                    sourceSize.height:  height * 2
                    source:             visible ? control.imageSource : ""
                    visible:            !!modelData && modelData.fullColorIcon
                }
                QGCColoredImage {
                    id:                 innerImage
                    anchors.fill:       parent
                    mipmap:             true
                    color:              control._currentContentColor
                    fillMode:           Image.PreserveAspectFit
                    sourceSize.height:  height * 2
                    visible:            !(modelData && modelData.fullColorIcon)

                    QGCColoredImage {
                        anchors.fill:       parent
                        source:             modelData ? modelData.alternateIconSource : ""
                        mipmap:             true
                        color:              control._currentContentColorSecondary
                        fillMode:           Image.PreserveAspectFit
                        sourceSize.height:  height * 2
                        visible:            source != "" && !!modelData && modelData.biColorIcon
                    }
                }
            }

            Text {
                id:                     innerText
                width:                  parent.width
                height:                 Math.round(14 * control._k)
                text:                   toolStripAction && toolStripAction.stripText ? toolStripAction.stripText : control.text
                color:                  control._currentContentColor
                horizontalAlignment:    Text.AlignHCenter
                verticalAlignment:      Text.AlignVCenter
                elide:                  Text.ElideRight
                maximumLineCount:       1
                font.family:            Theme.fontFamilyUi
                font.pixelSize:         Math.round(11.5 * control._k)
                minimumPixelSize:       Math.round(10.5 * control._k)
                fontSizeMode:           Text.HorizontalFit
                font.weight:            Font.Medium
                visible:                control.showLabel || control.imageSource == ""
            }
        }
    }

    background: Rectangle {
        id:             buttonBkRect
        radius:         Math.round((control.showLabel ? 19 : 13) * control._k)
        color:          control.checked || control.pressed ? "#3DFFFFFF"
                            : control.enabled && control.hovered ? "#1AFFFFFF" : "transparent"
        border.width:   control.visualFocus ? 1 : 0
        border.color:   Theme.telemetryAccent
    }
}
