#pragma once

#include "UnitTest.h"

class TagGridTest : public UnitTest
{
    Q_OBJECT

private slots:
    void _normalizeHeading_data();
    void _normalizeHeading();
    void _unroundedYaw();
    void _snapLaneSpan_data();
    void _snapLaneSpan();
    void _gridFollowsEdits();
    void _invalidGridCantBeUploaded();
    void _surveyDefaultsKept();
    void _newGridTerrainFollowOff();
    void _heightPrefill_data();
    void _heightPrefill();
    void _terrainUnavailable();
    void _terrainTimeout();
    void _heightWarning();
    void _lowestClearanceMaths();
    void _clearance_data();
    void _clearance();
    void _clearanceIncludesLegsOutAndBack();
    void _clearanceLegOut();
    void _clearanceVehicleBelowTerrain();
    void _clearanceWithQgcTerrain();
    void _terrainUnavailableWarning();
    void _summary();
    void _timeEstimate_data();
    void _timeEstimate();
    void _timeLimitCountsWaypoints();
    void _logLine();
};
