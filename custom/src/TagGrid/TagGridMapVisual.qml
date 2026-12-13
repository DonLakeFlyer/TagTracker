import QtQuick
import QtLocation

import QGroundControl.Controls
import QGroundControl.PlanView

/// Map visuals for a TagGridItem. The grid is changed through its editor's values, so its area can't be dragged.
TransectStyleMapVisuals {
    id: root

    objectName:         "tagGridMapVisual"
    polygonInteractive: false

    QGCDynamicObjectManager {
        id: outboundObjectManager
        Component.onCompleted: createObjects([outboundComponent], root.map, true)
    }

    Component {
        id: outboundComponent
        MapPolyline {
            objectName: "tagGridOutboundLeg"
            line.color: "white"
            line.width: 2
            path: root._missionItem.outboundPath
            visible: root._currentItem && !root._vertexDrag
            opacity: root.opacity
        }
    }
}
