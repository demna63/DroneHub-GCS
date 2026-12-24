import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls

import Custom

/// PX4 multirotor: a few numbers that set many. A negative value turns such a number off. Every change is staged.
StagedSetupPage {
    id:             configPage
    pageComponent:  pageComponent

    FactPanelController { id: controller }
    StagedFacts { id: stagedFacts; panel: controller }

    component SignedSwitch: ParamSwitch {
        property string param
        /// Used when the vehicle holds 0, which has no sign to turn around
        property real   fallback: 0
        Layout.fillWidth:   true
        label:              qsTr("Use")
        fact:               stagedFacts.fact(param)
        custom:             true
        checked:            value !== undefined && Number(value) >= 0
        onToggled: (on) => {
            const size = Math.abs(Number(value)) || fallback || 0.01
            error = stage.set(fact, on ? size : -size)
        }
    }

    Component {
        id: pageComponent

        Item {
            width:  availableWidth
            height: column.implicitHeight + configPage.bottomSpace

            ColumnLayout {
                id:         column
                spacing:    0
                width:      configPage.pageWidth

                ParamSection {
                    Layout.fillWidth:   true
                    visible:            stagedFacts.fact("SYS_VEHICLE_RESP") !== null
                    heading:            qsTr("Responsiveness")

                    ParamNote { text: qsTr("A higher value makes the vehicle react faster. Be aware that this affects braking as well, and a combination of slow responsiveness with high maximum velocity will lead to long braking distances.") }
                    SignedSwitch {
                        id:             respSwitch
                        param:          "SYS_VEHICLE_RESP"
                        fallback:       0
                        description:    qsTr("Enable responsiveness slider (if enabled, acceleration limit parameters and others are automatically set)").replace(/^[^(]*\((.*)\)$/, "$1")
                    }
                    ParamSlider {
                        Layout.fillWidth:   true
                        secondary:          true
                        visible:            respSwitch.checked
                        label:              qsTr("Responsiveness")
                        fact:               respSwitch.checked ? stagedFacts.fact("SYS_VEHICLE_RESP") : null
                        from:               0
                        to:                 1
                    }
                    ParamNote {
                        warning:    true
                        visible:    respSwitch.checked && Number(respSwitch.value) > 0.8
                        text:       qsTr("Warning: a high responsiveness requires a vehicle with large thrust-to-weight ratio. The vehicle might lose altitude otherwise.")
                    }
                }

                ParamSection {
                    Layout.fillWidth:   true
                    visible:            stagedFacts.fact("MPC_XY_VEL_ALL") !== null
                    heading:            qsTr("Horizontal velocity (m/s)")

                    ParamNote { text: qsTr("Limit the horizonal velocity (applies to all modes).") }
                    SignedSwitch {
                        id:             xySwitch
                        param:          "MPC_XY_VEL_ALL"
                        fallback:       0.5
                        description:    qsTr("Enable horizontal velocity slider (if enabled, individual velocity limit parameters are automatically set)").replace(/^[^(]*\((.*)\)$/, "$1")
                    }
                    ParamSlider {
                        Layout.fillWidth:   true
                        secondary:          true
                        visible:            xySwitch.checked
                        label:              qsTr("Horizontal velocity (m/s)")
                        fact:               xySwitch.checked ? stagedFacts.fact("MPC_XY_VEL_ALL") : null
                        from:               0.5
                        to:                 20
                    }
                }

                ParamSection {
                    Layout.fillWidth:   true
                    visible:            stagedFacts.fact("MPC_Z_VEL_ALL") !== null
                    heading:            qsTr("Vertical velocity (m/s)")

                    ParamNote { text: qsTr("Limit the vertical velocity (applies to all modes).") }
                    SignedSwitch {
                        id:             zSwitch
                        param:          "MPC_Z_VEL_ALL"
                        fallback:       0.2
                        description:    qsTr("Enable vertical velocity slider (if enabled, individual velocity limit parameters are automatically set)").replace(/^[^(]*\((.*)\)$/, "$1")
                    }
                    ParamSlider {
                        Layout.fillWidth:   true
                        secondary:          true
                        visible:            zSwitch.checked
                        label:              qsTr("Vertical velocity (m/s)")
                        fact:               zSwitch.checked ? stagedFacts.fact("MPC_Z_VEL_ALL") : null
                        from:               0.2
                        to:                 8
                    }
                }

                ParamSection {
                    Layout.fillWidth:   true
                    heading:            qsTr("Mission Turning Radius")

                    ParamSlider {
                        Layout.fillWidth:   true
                        label:              qsTr("Mission Turning Radius")
                        description:        qsTr("Increasing this leads to rounder turns in missions (corner cutting). Use the minimum value for accurate corner tracking.")
                        fact:               stagedFacts.fact("NAV_ACC_RAD")
                        from:               QGroundControl.unitsConversion.metersToAppSettingsHorizontalDistanceUnits(2)
                        to:                 QGroundControl.unitsConversion.metersToAppSettingsHorizontalDistanceUnits(16)
                    }
                }
            }
        }
    }
}
