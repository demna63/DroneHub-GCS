import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls
import QGroundControl.FactControls
import QGroundControl.AutoPilotPlugins.PX4

import Custom

/// PX4 flight modes and switches. Every change is staged (StagedParameters).
StagedSetupPage {
    id:             configPage
    pageComponent:  pageComponent

    Component {
        id: pageComponent

        Item {
            width:  availableWidth
            height: column.implicitHeight + configPage.bottomSpace

            property string sectionIdFilter: ""

            /// [parameter of the channel, parameter of the threshold]
            readonly property var _switches: {
                const list = [["RC_MAP_ARM_SW", "RC_ARMSWITCH_TH"], ["RC_MAP_GEAR_SW", "RC_GEAR_TH"], ["RC_MAP_KILL_SW", "RC_KILLSWITCH_TH"],
                              ["RC_MAP_LOITER_SW", "RC_LOITER_TH"], ["RC_MAP_OFFB_SW", "RC_OFFB_TH"], ["RC_MAP_RETURN_SW", "RC_RETURN_TH"]]
                if (controller.vehicle.vtol) {
                    list.push(["RC_MAP_TRANS_SW", "RC_TRANS_TH"])
                }
                if (controller.vehicle.fixedWing) {
                    list.push(["RC_MAP_FLAPS", ""])
                }
                return list
            }

            PX4SimpleFlightModesController { id: controller }
            StagedFacts { id: stagedFacts; panel: controller }

            ColumnLayout {
                id:         column
                spacing:    0
                width:      configPage.pageWidth

                ParamSection {
                    Layout.fillWidth:   true
                    visible:            sectionIdFilter === "" || sectionIdFilter === "Flight Modes"
                    heading:            qsTr("Flight Mode Settings")

                    ParamChoice {
                        Layout.fillWidth:   true
                        label:              qsTr("Mode Channel")
                        fact:               stagedFacts.fact("RC_MAP_FLTMODE")
                    }
                    Repeater {
                        model: 6
                        ParamChoice {
                            required property int index
                            Layout.fillWidth:   true
                            divider:            true
                            label:              qsTr("Flight Mode %1").arg(index + 1)
                            badge:              controller.activeFlightMode === index + 1 ? qsTr("Switch position") : ""
                            fact:               stagedFacts.fact("COM_FLTMODE" + (index + 1))
                        }
                    }
                }

                ParamSection {
                    Layout.fillWidth:   true
                    visible:            sectionIdFilter === "" || sectionIdFilter === "Switch Settings"
                    heading:            qsTr("Switch Settings")

                    Repeater {
                        model: _switches
                        ParamChoice {
                            required property int index
                            required property var modelData
                            readonly property var  threshold:   modelData[1] !== "" ? stagedFacts.fact(modelData[1]) : null
                            /// The vehicle's own channel: a staged one does nothing yet
                            readonly property int  channel:     fact ? Number(fact.rawValue) - 1 : -1
                            readonly property bool active: {
                                const limit = threshold ? Number(threshold.rawValue) : 0.5
                                const pwm = channel >= 0 ? controller.rcChannelValues[channel] : undefined
                                return pwm === undefined ? false : limit >= 0 ? pwm > 1000 + 1000 * limit : pwm <= 1000 + 1000 * limit
                            }
                            Layout.fillWidth:   true
                            divider:            index > 0
                            label:              fact ? fact.shortDescription : ""
                            badge:              active ? qsTr("Switch is on") : ""
                            fact:               stagedFacts.fact(modelData[0])
                        }
                    }
                    RCChannelMonitor {
                        Layout.fillWidth:   true
                        Layout.topMargin:   ScreenTools.defaultFontPixelHeight
                        twoColumn:          true
                    }
                }
            }
        }
    }
}
