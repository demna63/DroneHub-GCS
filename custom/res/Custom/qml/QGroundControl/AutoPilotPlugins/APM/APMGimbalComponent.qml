import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls
import QGroundControl.AutoPilotPlugins.APM

import Custom

/// ArduPilot gimbals. Every change is staged.
StagedSetupPage {
    id:             configPage
    pageComponent:  pageComponent

    APMGimbalParams { id: gimbalParams; instance: 1 }

    Component {
        id: pageComponent

        Item {
            width:  availableWidth
            height: column.implicitHeight + configPage.bottomSpace

            ColumnLayout {
                id:         column
                spacing:    0
                width:      configPage.pageWidth

                ParamNote {
                    visible:    gimbalParams.instanceCount === 0
                    text:       qsTr("Gimbal settings are not available for this firmware version.")
                }
                SegmentSwitch {
                    id:                 gimbalSwitch
                    Layout.topMargin:   Math.round(14 * ScreenTools.defaultFontPixelHeight / 16)
                    visible:            gimbalParams.instanceCount > 1
                    options:            [qsTr("Gimbal 1"), qsTr("Gimbal 2")]
                    onChosen:           (index) => { current = index }
                }
                Repeater {
                    model: Math.min(gimbalParams.instanceCount, 2)
                    APMGimbalInstance {
                        required property int index
                        Layout.fillWidth:   true
                        instance:           index + 1
                        visible:            gimbalSwitch.current === index
                    }
                }
            }
        }
    }
}
