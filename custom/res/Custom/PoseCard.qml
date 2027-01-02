import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// One of the positions in which the vehicle is held during a calibration. The position asked for now
/// stands out; the ones that are done carry a check mark.
Rectangle {
    id: root

    enum CalState { None, Incomplete, InProgress, Completed }   // as VehicleRotationCal

    property int    calState:       PoseCard.CalState.None
    property string name
    /// What to do now, shown while the position is the current one
    property string calInProgressText
    property url    imageSource

    readonly property bool _now:    calState === PoseCard.CalState.InProgress
    readonly property bool _done:   calState === PoseCard.CalState.Completed
    readonly property real _k:      ScreenTools.defaultFontPixelHeight / 16

    implicitHeight: column.implicitHeight + Math.round(20 * _k)
    radius:         Math.round(Theme.radiusCard * _k)
    color:          _now ? Theme.selectedFill : Theme.cardFill
    border.width:   _now ? Math.max(2, Math.round(2 * _k)) : 1
    border.color:   _now ? Theme.textPrimary : Theme.fieldEdge
    Behavior on color { ColorAnimation { duration: Theme.motionHover } }

    Accessible.role: Accessible.StaticText
    Accessible.name: name + (_now ? ", " + calInProgressText : _done ? ", ✓" : "")

    ColumnLayout {
        id:                 column
        anchors.left:       parent.left
        anchors.right:      parent.right
        anchors.top:        parent.top
        anchors.margins:    Math.round(10 * root._k)
        spacing:            Math.round(4 * root._k)

        Image {
            Layout.fillWidth:       true
            Layout.preferredHeight: Math.round(84 * root._k)
            source:                 root.imageSource
            fillMode:               Image.PreserveAspectFit
            smooth:                 true
            mipmap:                 true
            opacity:                root._now ? 1 : root._done ? 0.45 : 0.7
        }
        Text {
            Layout.fillWidth:       true
            horizontalAlignment:    Text.AlignHCenter
            wrapMode:               Text.WordWrap
            text:                   (root._done ? "✓ " : "") + root.name
            color:                  root._now ? Theme.textPrimary : Theme.textOnGlass
            font.family:            Theme.fontFamilyUi
            font.pixelSize:         Math.round(14 * root._k)
            fontSizeMode:           Text.HorizontalFit
            minimumPixelSize:       Math.round(11 * root._k)
            font.weight:            root._now ? Font.DemiBold : Font.Medium
        }
        // Keeps its line, so that the cards do not jump
        Text {
            Layout.fillWidth:       true
            horizontalAlignment:    Text.AlignHCenter
            text:                   root._now ? root.calInProgressText : " "
            color:                  Theme.textPrimary
            font.family:            Theme.fontFamilyUi
            font.pixelSize:         Math.round(13 * root._k)
            fontSizeMode:           Text.HorizontalFit
            minimumPixelSize:       Math.round(11 * root._k)
        }
    }
}
