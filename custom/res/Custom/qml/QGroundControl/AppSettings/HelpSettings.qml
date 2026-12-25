/****************************************************************************
 * DroneHub GCS — Settings > Help: our own pages first, then those of the projects it is built on.
 ****************************************************************************/

import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

import Custom

Rectangle {
    objectName:     "settingsPage_Help"
    color:          "transparent"
    anchors.fill:   parent

    readonly property bool flatSettingsGroups: true     // no frames, like the other settings pages
    readonly property real _k: ScreenTools.defaultFontPixelHeight / 16

    component HelpRow: RowLayout {
        id: row
        property string title
        property string description
        property string url

        Layout.fillWidth:   true
        spacing:            Math.round(16 * _k)

        ColumnLayout {
            Layout.fillWidth:   true
            spacing:            Math.round(2 * _k)

            Text {
                Layout.fillWidth:   true
                text:               row.title
                color:              Theme.textPrimary
                wrapMode:           Text.WordWrap
                font.family:        Theme.fontFamilyUi
                font.pixelSize:     Math.round(15 * _k)
                font.weight:        Font.Medium
            }
            Text {
                Layout.fillWidth:   true
                text:               row.description
                color:              Theme.textOnGlassQuiet
                wrapMode:           Text.WordWrap
                font.family:        Theme.fontFamilyUi
                font.pixelSize:     Math.round(13 * _k)
            }
        }
        QGCButton {
            text:               qsTr("Open")
            Accessible.name:    qsTr("Open") + ": " + row.title
            onClicked:          Qt.openUrlExternally(row.url)
        }
    }

    QGCFlickable {
        anchors.fill:   parent
        contentHeight:  column.height
        clip:           true

        ColumnLayout {
            id:         column
            width:      parent.width
            spacing:    Math.round(ScreenTools.defaultFontPixelHeight * 1.7)

            SettingsGroupLayout {
                Layout.fillWidth:   true
                heading:            "DroneHub GCS"

                HelpRow {
                    title:          qsTr("Operator guide")
                    description:    qsTr("How to fly, plan and set up a vehicle with this app, in Georgian")
                    url:            "https://github.com/demna63/DroneHub-GCS/blob/master/docs/OPERATOR_GUIDE_ka.md"
                }
                HelpRow {
                    title:          qsTr("Report a problem")
                    description:    qsTr("Open a report on GitHub: what you did, what happened, and the version of the app")
                    url:            "https://github.com/demna63/DroneHub-GCS/issues"
                }
                HelpRow {
                    title:          qsTr("DroneHub Georgia")
                    description:    "dronehub.ge"
                    url:            "https://dronehub.ge"
                }
            }

            SettingsGroupLayout {
                Layout.fillWidth:   true
                heading:            qsTr("Projects this app is built on")

                HelpRow {
                    title:          "QGroundControl"
                    description:    "docs.qgroundcontrol.com"
                    url:            "https://docs.qgroundcontrol.com"
                }
                HelpRow {
                    title:          "PX4"
                    description:    "docs.px4.io"
                    url:            "https://docs.px4.io"
                }
                HelpRow {
                    title:          "ArduPilot"
                    description:    "ardupilot.org/copter"
                    url:            "https://ardupilot.org/copter/"
                }
            }
        }
    }
}
