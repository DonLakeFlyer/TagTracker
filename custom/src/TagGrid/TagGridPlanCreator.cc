#include "TagGridPlanCreator.h"

#include <cmath>

#include "CustomLoggingCategory.h"
#include "CustomPlugin.h"
#include "CustomSettings.h"
#include "MissionController.h"
#include "MultiVehicleManager.h"
#include "ParameterManager.h"
#include "PlanMasterController.h"
#include "QGCApplication.h"
#include "QGCMAVLink.h"
#include "TagGridItem.h"
#include "Vehicle.h"

TagGridPlanCreator::TagGridPlanCreator(PlanMasterController* planMasterController, CustomPlugin* customPlugin)
    : PlanCreator(planMasterController, tr("Tag Grid"), QStringLiteral("/qmlimages/PlanCreator/SurveyPlanCreator.png"),
                  QGCMAVLink::allVehicleClasses())
    , _customPlugin(customPlugin)
{}

void TagGridPlanCreator::createPlan(const QGeoCoordinate& /*mapCenterCoord*/)
{
    Vehicle* const vehicle = MultiVehicleManager::instance()->activeVehicle();
    if (const QString error = checkVehicle(vehicle); !error.isEmpty()) {
        qgcApp()->showAppMessage(tr("Can't create a Tag Grid: %1").arg(error));
        return;
    }

    _planMasterController->removeAll();

    TagGridItem* const item = qobject_cast<TagGridItem*>(
        _missionController->insertComplexMissionItem(TagGridItem::itemName, vehicle->coordinate(), -1));
    if (!item) {
        qCWarning(CustomPluginLog) << "Tag grid item not created";
        return;
    }
    item->createGrid(gridParams(vehicle, _customPlugin->customSettings(), _customPlugin->unroundedHeadingDeg(vehicle)));
    _missionController->setCurrentPlanViewSeqNum(item->sequenceNumber(), true);
}

QString TagGridPlanCreator::checkVehicle(Vehicle* vehicle)
{
    if (!vehicle) {
        return tr("No vehicle connected");
    }
    if (!vehicle->airborne()) {
        return tr("Vehicle must be flying");
    }
    if (!vehicle->coordinate().isValid()) {
        return tr("Vehicle has no valid position");
    }
    return QString();
}

AutoGridSurvey::Params TagGridPlanCreator::gridParams(Vehicle* vehicle, CustomSettings* settings,
                                                      double unroundedHeadingDeg)
{
    AutoGridSurvey::Params params;
    if (!vehicle || !settings) {
        return params;
    }

    params.origin = vehicle->coordinate();
    if (std::isfinite(unroundedHeadingDeg)) {
        params.headingDeg = CustomPlugin::normalizeHeading(unroundedHeadingDeg);
    } else {
        params.headingDeg = CustomPlugin::normalizeHeading(vehicle->heading()->rawValue().toDouble());
        qCWarning(CustomPluginLog) << "No unrounded yaw from the vehicle yet, using its whole-degree heading:"
                                   << params.headingDeg;
    }
    params.altitudeM = vehicle->altitudeRelative()->rawValue().toDouble();
    params.altitudeAmslM = vehicle->altitudeAMSL()->rawValue().toDouble();

    params.laneDirection = (settings->gridLaneDirection()->rawValue().toUInt() == CustomSettings::GridLanesAcross)
                               ? AutoGridSurvey::LaneDirection::Across
                               : AutoGridSurvey::LaneDirection::Along;
    params.widthM = settings->gridWidth()->rawValue().toDouble();
    params.depthM = settings->gridDepth()->rawValue().toDouble();
    params.spacingM = settings->gridLaneSpacing()->rawValue().toDouble();
    params.cruiseSpeedMS = settings->gridCruiseSpeed()->rawValue().toDouble();
    params.startSide = (settings->gridStartSide()->rawValue().toUInt() == CustomSettings::GridStartRight)
                           ? AutoGridSurvey::StartSide::Right
                           : AutoGridSurvey::StartSide::Left;
    params.turnaroundM = settings->gridTurnaroundDistance()->rawValue().toDouble();
    params.alternateTransects = settings->gridAlternateTransects()->rawValue().toBool();

    static const QString maxSpeedParam = QStringLiteral("MPC_XY_VEL_MAX");
    ParameterManager* const parameterManager = vehicle->parameterManager();
    if (parameterManager && parameterManager->parameterExists(ParameterManager::defaultComponentId, maxSpeedParam)) {
        params.maxSpeedMS =
            parameterManager->getParameter(ParameterManager::defaultComponentId, maxSpeedParam)->rawValue().toDouble();
    }
    return params;
}
