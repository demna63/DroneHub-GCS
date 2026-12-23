import QtQuick

import QGroundControl
import QGroundControl.Controls

/// File or folder path.
SettingRow {
    id:             root
    description:    fact && fact.rawValue !== "" ? fact.value : defaultText

    property string dialogTitle:    label
    property bool   selectFolder:   true
    property var    nameFilters:    []
    property string defaultText:    qsTr("<not set>")

    SettingButton {
        text:       qsTr("Browse")
        onClicked:  browseDialog.openForLoad()

        QGCFileDialog {
            id:                 browseDialog
            title:              root.dialogTitle
            folder:             root.fact ? root.fact.rawValue : ""
            selectFolder:       root.selectFolder
            nameFilters:        root.nameFilters
            onAcceptedForLoad:  (file) => root.fact.rawValue = file
        }
    }
}
