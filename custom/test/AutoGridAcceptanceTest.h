#pragma once

#include "UnitTest.h"

/// Auto Grid against reference plans written from the spec (custom/test/data/autogrid_ref), loaded with QGC's own plan
/// loader: an independent check of the builder's Survey settings (spec §14, T5 Change 2).
class AutoGridAcceptanceTest : public UnitTest
{
    Q_OBJECT

private slots:
    void _matchesReferencePlan_data();
    void _matchesReferencePlan();
    void _phase2bSurveyOptions();
};
