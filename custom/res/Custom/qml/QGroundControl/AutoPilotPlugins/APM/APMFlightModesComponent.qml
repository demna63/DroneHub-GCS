import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls
import QGroundControl.AutoPilotPlugins.APM

import Custom

/// ArduPilot flight modes and switch options. Every change is staged (StagedParameters).
StagedSetupPage {
    id:             configPage
    pageComponent:  pageComponent

    Component {
        id: pageComponent

        Item {
            width:  availableWidth
            height: column.implicitHeight + configPage.bottomSpace

            readonly property var _pwmRanges: ["0 - 1230", "1231 - 1360", "1361 - 1490", "1491 - 1620", "1621 - 1749", "1750 +"]

            APMFlightModesComponentController { id: controller }
            StagedFacts { id: stagedFacts; panel: controller }

            ColumnLayout {
                id:         column
                spacing:    0
                width:      configPage.pageWidth

                ParamSection {
                    Layout.fillWidth:   true
                    heading:            qsTr("Flight Mode Settings") + (channelRow.fact ? "" : qsTr(" (Channel 5)"))

                    ParamChoice {
                        id:                 channelRow
                        Layout.fillWidth:   true
                        label:              qsTr("Flight mode channel:").replace(/:$/, "")
                        fact:               stagedFacts.fact(controller.modeChannelParam)
                    }
                    Repeater {
                        model: 6
                        ParamChoice {
                            required property int index
                            Layout.fillWidth:   true
                            divider:            index > 0 || channelRow.visible
                            label:              qsTr("Flight Mode ") + (index + 1)
                            description:        "PWM " + _pwmRanges[index]
                            badge:              controller.activeFlightMode === index + 1 ? qsTr("Switch position") : ""
                            fact:               stagedFacts.fact(controller.modeParamPrefix + (index + 1))
                        }
                    }
                }

                ParamSection {
                    Layout.fillWidth:   true
                    visible:            controller.simpleModesSupported
                    heading:            qsTr("Simple Mode")

                    ParamFlags {
                        Layout.fillWidth:   true
                        label:              qsTr("Simple")
                        description:        qsTr("The sticks keep the directions of the moment of arming, wherever the nose points")
                        fact:               stagedFacts.fact("SIMPLE")
                    }
                    ParamFlags {
                        Layout.fillWidth:   true
                        label:              qsTr("Super-Simple")
                        description:        qsTr("The sticks move the vehicle to and from the home position. Needs GPS")
                        fact:               stagedFacts.fact("SUPER_SIMPLE")
                    }
                }

                ParamSection {
                    Layout.fillWidth:   true
                    heading:            qsTr("Switch Options")

                    Repeater {
                        model: 11
                        ParamChoice {
                            required property int index
                            readonly property int channel: index + 6
                            Layout.fillWidth:   true
                            divider:            index > 0
                            label:              qsTr("Channel option %1 :").arg(channel).replace(/ ?:$/, "")
                            badge:              controller.channelOptionEnabled[index] ? qsTr("Switch is on") : ""
                            fact:               stagedFacts.fact("RC" + channel + "_OPTION")
                        }
                    }
                }
            }
        }
    }
}
