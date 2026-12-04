#pragma once

#include "UnitTest.h"

class AutoGridPreviewTest : public UnitTest
{
    Q_OBJECT

protected slots:
    void init() override;
    void cleanup() override;

private slots:
    void _startLatches();
    void _confirmMessage();
    void _adjustRebuilds();
    void _clamping_data();
    void _clamping();
    void _depthSnapsToWholeLanes();
    void _validationLimitsBlockStart();
    void _stages();
    void _movedTooFar_data();
    void _movedTooFar();
    void _clear();
    void _onlyEditorAdjusts();
    void _terrainCheckboxFollowsAvailability();
    void _terrainLostTurnsItOff();
    void _qgcTerrainQueryEnablesTerrain();
    void _terrainFollowingBuildsBeforeStart();
    void _terrainTimeoutBlocksStart();
    void _speedRow();
    void _heightAboveGround();
    void _missionControllerForProfile();
    void _heightSoftMax();
    void _displayUnits_data();
    void _displayUnits();
    void _displayFollowsUnitsChange();
    void _alongWidthSnapsToEvenLanes();
    void _laneDirectionToggle();
    void _lowestClearanceMaths();
    void _clearance_data();
    void _clearance();
    void _clearanceIncludesLegsOutAndBack();
    void _clearanceWithQgcTerrain();
    void _terrainUnavailableWarning();

private:
    /// The app's unit settings before the test, restored in cleanup(); every test starts metric
    QVariantList _savedUnits;
};
