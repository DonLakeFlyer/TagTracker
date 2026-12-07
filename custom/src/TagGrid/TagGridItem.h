#pragma once

#include "AutoGridSurveyBuilder.h"
#include "Fact.h"
#include "SurveyComplexItem.h"

class CustomSettings;

/// The Survey of a tag grid plan: a small grid ahead of the vehicle pose it was created from. Its editor
/// shows the grid's values instead of Survey's options, and every change rebuilds the grid (AutoGridSurveyBuilder).
/// The values start from the settings and apply to this plan only.
///
/// Saving writes a plain Survey, so a reloaded plan flies the same path but opens with Survey's own editor.
class TagGridItem : public SurveyComplexItem
{
    Q_OBJECT

    Q_PROPERTY(Fact* laneDirection READ laneDirection CONSTANT)
    Q_PROPERTY(Fact* width READ width CONSTANT)
    Q_PROPERTY(Fact* depth READ depth CONSTANT)
    Q_PROPERTY(Fact* laneSpacing READ laneSpacing CONSTANT)
    Q_PROPERTY(Fact* cruiseSpeed READ cruiseSpeed CONSTANT)
    Q_PROPERTY(Fact* startSide READ startSide CONSTANT)
    Q_PROPERTY(Fact* terrainFollow READ terrainFollow CONSTANT)
    Q_PROPERTY(Fact* heightAboveGround READ heightAboveGround CONSTANT)
    /// Why the grid can't be flown, empty when it can
    Q_PROPERTY(QString gridError READ gridError NOTIFY gridChanged)
    Q_PROPERTY(int laneCount READ laneCount NOTIFY gridChanged)
    Q_PROPERTY(double estimatedMinutes READ estimatedMinutes NOTIFY gridChanged)

public:
    TagGridItem(PlanMasterController* masterController, bool flyView, CustomSettings* settings);

    /// Builds the grid from a vehicle pose and the settings' values. The item must already be in the mission.
    void createGrid(const AutoGridSurvey::Params& params);

    Fact* laneDirection() { return &_laneDirectionFact; }

    Fact* width() { return &_widthFact; }

    Fact* depth() { return &_depthFact; }

    Fact* laneSpacing() { return &_laneSpacingFact; }

    Fact* cruiseSpeed() { return &_cruiseSpeedFact; }

    Fact* startSide() { return &_startSideFact; }

    Fact* terrainFollow() { return &_terrainFollowFact; }

    Fact* heightAboveGround() { return &_heightAboveGroundFact; }

    QString gridError() const { return _builder.error(); }

    int laneCount() const { return _builder.laneCount(); }

    double estimatedMinutes() const { return _builder.estimatedTimeS() / 60.0; }

    const AutoGridSurveyBuilder& builder() const { return _builder; }

    /// Type name for MissionController::insertComplexMissionItem
    static constexpr const char* itemName = "TagGrid";

signals:
    void gridChanged();

private slots:
    void _rebuild();

private:
    CustomSettings* _settings = nullptr;
    AutoGridSurvey::Params _params;
    bool _created = false;
    bool _updatingFacts = false;

    Fact _laneDirectionFact;
    Fact _widthFact;
    Fact _depthFact;
    Fact _laneSpacingFact;
    Fact _cruiseSpeedFact;
    Fact _startSideFact;
    Fact _terrainFollowFact;
    Fact _heightAboveGroundFact;

    AutoGridSurveyBuilder _builder;
};
