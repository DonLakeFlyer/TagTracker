import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls
import QGroundControl.FactControls

/// Editor for a TagGridItem: the grid's values, each change rebuilding the grid
Rectangle {
    id: root

    required property var missionItem
    required property real availableWidth

    readonly property real _margin: ScreenTools.defaultFontPixelWidth / 2

    objectName: "tagGridEditor"
    width:      availableWidth
    height:     editorColumn.y + editorColumn.height + _margin
    color:      qgcPal.windowPanel
    radius:     ScreenTools.defaultFontPixelWidth / 2

    QGCPalette { id: qgcPal; colorGroupEnabled: true }

    ColumnLayout {
        id:                 editorColumn
        anchors.margins:    root._margin
        anchors.top:        parent.top
        anchors.left:       parent.left
        anchors.right:      parent.right
        spacing:            root._margin

        LabelledFactComboBox {
            Layout.fillWidth:   true
            label:              qsTr("Lanes")
            fact:               root.missionItem.laneDirection
        }

        FactTextFieldSlider {
            Layout.fillWidth:   true
            allowUsingMinMax:   true
            label:              qsTr("Width")
            fact:               root.missionItem.width
        }

        FactTextFieldSlider {
            Layout.fillWidth:   true
            allowUsingMinMax:   true
            label:              qsTr("Depth")
            fact:               root.missionItem.depth
        }

        FactTextFieldSlider {
            Layout.fillWidth:   true
            allowUsingMinMax:   true
            label:              qsTr("Lane spacing")
            fact:               root.missionItem.laneSpacing
        }

        FactTextFieldSlider {
            Layout.fillWidth:   true
            allowUsingMinMax:   true
            label:              qsTr("Speed")
            fact:               root.missionItem.cruiseSpeed
        }

        LabelledFactComboBox {
            Layout.fillWidth:   true
            label:              qsTr("Start side")
            fact:               root.missionItem.startSide
        }

        FactCheckBoxSlider {
            objectName:         "tagGridEditor_terrainFollow"
            Layout.fillWidth:   true
            text:               qsTr("Terrain following")
            fact:               root.missionItem.terrainFollow
            enabled:            root.missionItem.terrainFollowAvailable
        }

        QGCLabel {
            objectName:         "tagGridEditor_terrainStatus"
            Layout.fillWidth:   true
            wrapMode:           Text.WordWrap
            text:               root.missionItem.terrainStatus
            visible:            text !== ""
        }

        FactTextFieldSlider {
            id:                 heightField
            objectName:         "tagGridEditor_heightAboveGround"
            Layout.fillWidth:   true
            allowUsingMinMax:   true
            label:              qsTr("Height above ground")
            fact:               root.missionItem.heightAboveGround
            visible:            root.missionItem.terrainFollow.rawValue
        }

        // The value shows red above the legal ceiling
        Binding {
            target:     heightField.textField.textField
            property:   "textColor"
            value:      root.missionItem.heightWarning !== "" ? qgcPal.colorRed : qgcPal.textPrimary
        }

        QGCLabel {
            objectName:         "tagGridEditor_heightWarning"
            Layout.fillWidth:   true
            wrapMode:           Text.WordWrap
            color:              qgcPal.colorRed
            text:               root.missionItem.heightWarning
            visible:            root.missionItem.terrainFollow.rawValue && text !== ""
        }

        QGCLabel {
            objectName:         "tagGridEditor_summary"
            Layout.fillWidth:   true
            wrapMode:           Text.WordWrap
            text:               qsTr("%1 lanes, about %2 min").arg(root.missionItem.laneCount).arg(root.missionItem.estimatedMinutes.toFixed(1))
            visible:            root.missionItem.gridError === ""
        }

        QGCLabel {
            objectName:         "tagGridEditor_clearance"
            Layout.fillWidth:   true
            wrapMode:           Text.WordWrap
            color:              root.missionItem.clearanceLow ? qgcPal.colorRed : qgcPal.textPrimary
            text:               root.missionItem.clearanceText
            visible:            root.missionItem.gridError === "" && text !== ""
        }

        QGCLabel {
            objectName:         "tagGridEditor_terrainUnavailable"
            Layout.fillWidth:   true
            wrapMode:           Text.WordWrap
            color:              qgcPal.colorOrange
            text:               root.missionItem.terrainUnavailableText
            visible:            root.missionItem.gridError === "" && text !== ""
        }

        QGCLabel {
            objectName:         "tagGridEditor_error"
            Layout.fillWidth:   true
            wrapMode:           Text.WordWrap
            color:              qgcPal.warningText
            text:               root.missionItem.gridError
            visible:            root.missionItem.gridError !== ""
        }
    }
}
