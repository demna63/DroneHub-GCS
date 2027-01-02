import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

/// A calibration that runs: its name, how far it is, what to do now and the two buttons. The controllers
/// of QGC write into the aliases: `value` of the bar, `enabled` of the buttons, lines into the log.
ColumnLayout {
    id: root

    property string heading
    /// The vehicle reports how far this calibration is
    property bool   measured:       false
    property alias  progressBar:    bar
    property alias  nextButton:     nextButton
    property alias  cancelButton:   cancelButton
    property alias  helpText:       helpText
    property alias  log:            log
    /// Between the text and the log
    default property alias content: slot.data

    signal next()
    signal cancel()

    readonly property real _k: ScreenTools.defaultFontPixelHeight / 16

    spacing: Math.round(12 * _k)

    RowLayout {
        Layout.fillWidth:   true
        spacing:            Math.round(10 * root._k)

        Text {
            Layout.fillWidth:   true
            text:               root.heading
            fontSizeMode:       Text.HorizontalFit
            minimumPixelSize:   Math.round(12 * root._k)
            color:              Theme.textPrimary
            font.family:        Theme.fontFamilyUi
            font.pixelSize:     Math.round(20 * root._k)
            font.weight:        Font.DemiBold
        }
        Text {
            visible:        root.measured
            text:           Math.round(Math.max(0, Math.min(1, bar.value)) * 100) + " %"
            color:          Theme.textPrimary
            font.family:    Theme.fontFamilyUi
            font.pixelSize: Math.round(20 * root._k)
            font.weight:    Font.DemiBold
        }
    }

    Rectangle {
        id:                     bar
        objectName:             "sensorsSetup_progressBar"
        property real value:    0   ///< 0..1
        Layout.fillWidth:       true
        Layout.preferredHeight: Math.round(10 * root._k)
        visible:                root.measured
        radius:                 height / 2
        color:                  Theme.meterTrack
        Accessible.role:        Accessible.ProgressBar
        Accessible.name:        root.heading

        Rectangle {
            width:              Math.max(parent.height, parent.width * Math.max(0, Math.min(1, bar.value)))
            height:             parent.height
            radius:             parent.radius
            visible:            bar.value > 0
            color:              Theme.textPrimary
            Behavior on width   { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }
        }
    }

    Text {
        id:                 helpText
        Layout.fillWidth:   true
        visible:            text !== ""
        wrapMode:           Text.WordWrap
        color:              Theme.textPrimary
        font.family:        Theme.fontFamilyUi
        font.pixelSize:     Math.round(16 * root._k)
    }

    ColumnLayout {
        id:                 slot
        Layout.fillWidth:   true
        spacing:            0
    }

    Text {
        id:                 log
        objectName:         "calibrationLog"
        Layout.fillWidth:   true
        visible:            text !== ""
        wrapMode:           Text.WordWrap
        lineHeight:         1.25
        color:              Theme.textPrimary
        font.family:        Theme.fontFamilyUi
        font.pixelSize:     Math.round(15 * root._k)
        // Texts of the vehicle are not markup
        textFormat:         Text.PlainText

        // Called from C++ with a QString, so the types have to be written
        function append(line: string): void {
            text += (text === "" ? "" : "\n") + line
        }
    }

    RowLayout {
        Layout.topMargin:   Math.round(4 * root._k)
        spacing:            Math.round(10 * root._k)

        SettingButton {
            id:         nextButton
            objectName: "sensorsSetup_nextButton"
            // Pressed with the vehicle in the other hand
            Layout.preferredHeight: Math.round(52 * root._k)
            Layout.preferredWidth:  Math.max(implicitWidth, Math.round(190 * root._k))
            text:       qsTr("Next")
            enabled:    false
            onClicked:  root.next()
        }
        SettingButton {
            id:         cancelButton
            objectName: "sensorsSetup_cancelButton"
            Layout.preferredHeight: Math.round(52 * root._k)
            Layout.preferredWidth:  Math.max(implicitWidth, Math.round(140 * root._k))
            text:       qsTr("Cancel")
            enabled:    false
            onClicked:  root.cancel()
        }
    }
}
