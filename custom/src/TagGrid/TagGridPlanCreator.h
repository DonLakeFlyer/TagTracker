#pragma once

#include "AutoGridSurveyBuilder.h"
#include "PlanCreator.h"

class CustomPlugin;
class CustomSettings;
class Vehicle;

/// Plan template for locating a tag more exactly: a TagGridItem grid ahead of the flying vehicle
class TagGridPlanCreator : public PlanCreator
{
    Q_OBJECT

public:
    TagGridPlanCreator(PlanMasterController* planMasterController, CustomPlugin* customPlugin);

    Q_INVOKABLE void createPlan(const QGeoCoordinate& mapCenterCoord) final;

    /// Empty when a grid can be created from the vehicle, otherwise a user-facing reason
    [[nodiscard]] static QString checkVehicle(Vehicle* vehicle);

    /// The vehicle's pose and the settings' grid values
    /// @param unroundedHeadingDeg NaN uses the vehicle's whole-degree heading
    [[nodiscard]] static AutoGridSurvey::Params gridParams(Vehicle* vehicle, CustomSettings* settings,
                                                           double unroundedHeadingDeg);

private:
    CustomPlugin* _customPlugin = nullptr;
};
