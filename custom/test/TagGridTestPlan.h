#pragma once

#include <memory>

#include "MissionController.h"
#include "MissionItem.h"
#include "MissionSettingsItem.h"
#include "PlanMasterController.h"
#include "QmlObjectListModel.h"
#include "TagGridItem.h"

/// An offline Plan-view plan with its home set, as the Plan view has before a template can be picked
inline std::unique_ptr<PlanMasterController> tagGridOfflinePlan(const QGeoCoordinate& home)
{
    auto plan = std::make_unique<PlanMasterController>();
    plan->setFlyView(false);
    plan->start();
    plan->missionController()->setHomePosition(home);
    return plan;
}

/// The mission as QGC sends a plan (MissionController's conversion): the planned home item at index 0, which
/// PlanManager drops for PX4, then every visual item's items, then the mission end action. The caller owns the items.
inline QList<MissionItem*> tagGridPlanMissionItems(PlanMasterController* plan, QObject* missionItemParent = nullptr)
{
    QList<MissionItem*> items;
    QmlObjectListModel* const visualItems = plan->missionController()->visualItems();
    int lastSequenceNumber = 0;
    for (int i = 0; i < visualItems->count(); i++) {
        VisualMissionItem* const visualItem = visualItems->value<VisualMissionItem*>(i);
        lastSequenceNumber = visualItem->lastSequenceNumber();
        visualItem->appendMissionItems(items, missionItemParent);
    }
    if (MissionSettingsItem* const settingsItem = visualItems->value<MissionSettingsItem*>(0)) {
        (void) settingsItem->addMissionEndAction(items, lastSequenceNumber + 1, missionItemParent);
    }
    return items;
}

/// A tag grid item in the plan, not yet created. Null if QGC couldn't make it.
inline TagGridItem* tagGridInsertItem(PlanMasterController* plan, const QGeoCoordinate& origin)
{
    return qobject_cast<TagGridItem*>(
        plan->missionController()->insertComplexMissionItem(TagGridItem::itemName, origin, -1));
}
