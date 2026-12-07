#pragma once

#include "AutoGridSurveyBuilder.h"
#include "MissionController.h"
#include "MissionItem.h"
#include "MissionSettingsItem.h"
#include "PlanMasterController.h"
#include "QmlObjectListModel.h"
#include "SurveyComplexItem.h"

/// An offline Plan-view plan, home at the grid's origin, holding one stock Survey
class AutoGridTestPlan
{
protected:
    explicit AutoGridTestPlan(const QGeoCoordinate& origin)
    {
        _plan.setFlyView(false);
        _plan.start();
        _plan.missionController()->setHomePosition(origin);
        // As CustomPlugin::createComplexMissionItem creates a tag grid's survey
        const AutoGridSurvey::SurveyDefaultsKeeper surveyDefaultsKeeper;
        _planSurvey = qobject_cast<SurveyComplexItem*>(
            _plan.missionController()->insertComplexMissionItem(SurveyComplexItem::canonicalName, origin, -1));
    }

    PlanMasterController _plan;
    SurveyComplexItem* _planSurvey = nullptr;
};

/// AutoGridSurveyBuilder's grid for the params, built into its own AutoGridTestPlan
class AutoGridTestBuilder : private AutoGridTestPlan, public AutoGridSurveyBuilder
{
public:
    explicit AutoGridTestBuilder(const AutoGridSurvey::Params& params)
        : AutoGridTestPlan(params.origin)
        , AutoGridSurveyBuilder(&_plan, _planSurvey)
    {
        build(params);
    }

    /// The grid was built and the plan can be uploaded. A terrain-following grid waits for QGC's terrain heights.
    bool planReady() const
    {
        return ready() &&
               (planMasterController()->missionController()->readyForSaveState() == VisualMissionItem::ReadyForSave);
    }

    /// The build failed, or the plan can be uploaded
    bool settled() const { return !ready() || planReady(); }

    /// The mission as QGC sends a plan (MissionController's conversion): the planned home item at index 0, which
    /// PlanManager drops for PX4, then the mission start items, the lead-in waypoint (across the heading), Survey's
    /// items, the lead-out waypoint (across the heading) and the return waypoint. The caller owns the items. Empty
    /// unless planReady().
    QList<MissionItem*> planItems(QObject* missionItemParent = nullptr) const
    {
        QList<MissionItem*> items;
        if (!planReady()) {
            return items;
        }
        QmlObjectListModel* const visualItems = planMasterController()->missionController()->visualItems();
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
};
