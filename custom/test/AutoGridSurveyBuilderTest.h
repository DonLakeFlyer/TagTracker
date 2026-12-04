#pragma once

#include "UnitTest.h"

class AutoGridSurveyBuilderTest : public UnitTest
{
    Q_OBJECT

private slots:
    void _gridAngle_data();
    void _gridAngle();
    void _polygonAndAngle_data();
    void _polygonAndAngle();
    void _surveyOptions();
    void _firstTransectOnStartSide_data();
    void _firstTransectOnStartSide();
    void _alternateTransectOrder();
    void _planItems();
    void _surveyItemsUnchanged();
    void _surveyItemsWithoutLeadInOut_data();
    void _surveyItemsWithoutLeadInOut();
    void _leadIn_data();
    void _leadIn();
    void _leadOut_data();
    void _leadOut();
    void _leadInOutClamped_data();
    void _leadInOutClamped();
    void _flightPathAndTime();
    void _validation_data();
    void _validation();
    void _lanesOnIntendedRows_data();
    void _lanesOnIntendedRows();
    void _lanesOnRowsSweep();
    void _laneOnEdgeWidensPolygon();
    void _heightAboveGroundValidation();
    void _planViewSurveyDefaultsRestored();
    void _terrainFollowing();
    void _terrainTimeoutFails();
    void _plannedHomeAltitude();
    void _alongLanes_data();
    void _alongLanes();
    void _alongValidation_data();
    void _alongValidation();
    void _alongLaneOnEdge();
    void _alongTerrainFollowing();
};
