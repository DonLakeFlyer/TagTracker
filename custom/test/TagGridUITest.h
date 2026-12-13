#pragma once

#include "QmlUITestBase.h"

class MissionController;
class VisualMissionItem;

/// The tag grid item in the real Plan view: it gets its own editor in the inspector
class TagGridUITest : public QmlUITestBase
{
    Q_OBJECT

private slots:
    void _itemShowsGridEditor();

private:
    /// Boots the UI, opens the Plan view and sets the plan home by clicking the map
    void _openPlanViewWithHome();
    MissionController* _missionController();
    /// Selects the item's row and returns its editor from the inspector, null if it didn't load
    QQuickItem* _inspectorEditor(VisualMissionItem* item);
};
