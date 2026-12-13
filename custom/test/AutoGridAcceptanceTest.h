#pragma once

#include "UnitTest.h"

/// The tag grid against reference plans written from the spec (custom/test/data/autogrid_ref) as a stock QGC Survey
/// between plain waypoints, loaded with QGC's own plan loader: an independent check that the grid's one item flies the
/// path QGC's Survey would.
class AutoGridAcceptanceTest : public UnitTest
{
    Q_OBJECT

private slots:
    void _matchesReferencePlan_data();
    void _matchesReferencePlan();
    void _defaultsMatchFlownSurvey();
};
