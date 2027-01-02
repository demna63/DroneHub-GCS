import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

import Custom

ColumnLayout {
    id:                 control
    spacing:            _margins / 2
    implicitWidth:      _contentLayout.implicitWidth + (_margins * 2)
    implicitHeight:     _contentLayout.implicitHeight + (_margins * 2)

    default property alias contentItem: _contentLayout.data

    property alias contentSpacing: _contentLayout.spacing

    /// Width that the rows need, without the heading and its description (these wrap)
    readonly property real rowsImplicitWidth: outerRect.implicitWidth

    property string defaultBorderColor  : Theme.toastBorder
    property string outerBorderColor    : defaultBorderColor

    property string defaultHeadingPointSize:    ScreenTools.defaultFontPointSize + 1
    property string headingPointSize:           defaultHeadingPointSize

    property string heading
    property string headingDescription
    property bool   showDividers:       true
    property bool   showBorder:         true

    property real _margins: ScreenTools.defaultFontPixelHeight / 2

    /// Set when the group sits on a settings page (SettingsPage.flatSettingsGroups): rows on glass
    /// with hairlines between them, no frame.
    property bool _flat: false
    property var  _page: null
    readonly property bool _framed: showBorder && !_flat

    Component.onCompleted: {
        for (let item = parent; item; item = item.parent) {
            if (item.flatSettingsGroups === true) {
                _page = item
                _flat = true
                break
            }
        }
    }

    // We work with a y sorted list of children for divider visibility checks
    property var _ySortedChildren: {
        let arr = []
        for (let c of _contentLayout.children)
            arr.push(c)
        arr.sort((a, b) => a.y - b.y)
        return arr
    }

    ColumnLayout {
        Layout.leftMargin:  _flat ? 0 : _margins
        Layout.fillWidth:   true
        spacing:            0
        visible:            heading !== "" && !(_page && _page.pageTitle === heading)

        QGCLabel {
            Layout.fillWidth:       true
            Layout.preferredWidth:  _flat ? 1 : -1
            wrapMode:               _flat ? Text.WordWrap : Text.NoWrap
            text:           heading
            font.pointSize: _flat ? ScreenTools.defaultFontPointSize * 1.5 : headingPointSize
            font.family:    Theme.fontFamilyUi
            font.bold:      true
        }

        QGCLabel {
            Layout.fillWidth:   true
            Layout.preferredWidth: _flat ? 1 : -1   // on a settings page a long text wraps instead of widening it
            text:               headingDescription
            wrapMode:           Text.WordWrap
            font.pointSize:     _flat ? ScreenTools.defaultFontPointSize * 1.15 : ScreenTools.smallFontPointSize
            color:              _flat ? Theme.textOnGlassQuiet : Theme.textPrimary
            visible:            headingDescription !== ""
        }
    }

    Rectangle {
        id:                 outerRect
        Layout.fillWidth:   true
        implicitWidth:      _contentLayout.implicitWidth + (_framed ? _margins * 2 : 0)
        implicitHeight:     _contentLayout.implicitHeight + (_framed ? _margins * 2: 0)
        color:              "transparent"
        border.color:       outerBorderColor
        border.width:       _framed ? 1 : 0
        radius:             Theme.toastRadius

        Repeater {
            model: showDividers ? _ySortedChildren.length : 0

            Rectangle {
                x:          _framed ? _margins : 0
                y:          _contentItem ? (_contentItem.y + _contentItem.height + _margins + (_framed ? _margins : 0)) : 0
                width:      parent.width - (_framed ? _margins * 2 : 0)
                height:     1
                color:      _flat ? Theme.rowDivider : Theme.toastDivider
                visible:    _contentItem ? _isContentItemVisible() : false

                property var _contentItem: index < _ySortedChildren.length ? _ySortedChildren[index] : undefined

                function _isRepeater(item) {
                    return item && item.toString().startsWith("QQuickRepeater");
                }

                function _isContentItemVisible() {
                    if (!_contentItem || !_contentItem.visible || _isRepeater(_contentItem)) {
                        return false
                    }
                    // Any children after this one visually from top to bottom must be visible to show divider
                    for (let i = index + 1; i < _ySortedChildren.length; ++i) {
                        if (!_ySortedChildren[i] || _isRepeater(_ySortedChildren[i])) {
                            continue
                        }
                        if (_ySortedChildren[i].visible) {
                            return true
                        }
                    }
                    return false
                }
            }
        }

        ColumnLayout {
            id:                 _contentLayout
            x:                  _framed ? _margins : 0
            y:                  _framed ? _margins : 0
            width:              parent.width - (_framed ? _margins * 2 : 0)
            spacing:            _margins * (showDividers ? 2 : 1)
        }
    }
}
