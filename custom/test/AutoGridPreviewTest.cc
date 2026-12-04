#include "AutoGridPreviewTest.h"

#include <algorithm>
#include <cmath>

#include <QtCore/QPointer>
#include <QtCore/QScopeGuard>
#include <QtTest/QSignalSpy>
#include <QtTest/QTest>

#include "AutoGridPreview.h"
#include "AutoGridSurveyBuilder.h"
#include "CameraCalc.h"
#include "Fact.h"
#include "MissionController.h"
#include "MissionItem.h"
#include "PlanMasterController.h"
#include "SettingsManager.h"
#include "SimpleMissionItem.h"
#include "SurveyComplexItem.h"
#include "TerrainTest.h"
#include "UnitsSettings.h"

namespace {

/// The app's horizontal distance, vertical distance and speed unit settings
QList<Fact*> previewUnitsFacts()
{
    UnitsSettings* const units = SettingsManager::instance()->unitsSettings();
    return {units->horizontalDistanceUnits(), units->verticalDistanceUnits(), units->speedUnits()};
}

void previewSetUnits(uint horizontal, uint vertical, uint speed)
{
    const QList<Fact*> facts = previewUnitsFacts();
    facts[0]->setRawValue(horizontal);
    facts[1]->setRawValue(vertical);
    facts[2]->setRawValue(speed);
}

// The settings' min/max (Custom.SettingsGroup.json)
const AutoGridPreview::Limits previewTestLimits{
    .widthMin = 10.0,
    .widthMax = 500.0,
    .depthMin = 10.0,
    .depthMax = 500.0,
    .spacingMin = 2.0,
    .spacingMax = 100.0,
};

AutoGridSurvey::Params previewTestParams()
{
    AutoGridSurvey::Params params;                                 // the settings' defaults: 100 × 100 m, 20 m lanes
    params.laneDirection = AutoGridSurvey::LaneDirection::Across;  // Along has its own tests
    params.origin = QGeoCoordinate(47.3977, 8.5456);
    params.headingDeg = 37.5;
    params.altitudeM = 30.0;
    params.maxSpeedMS = 12.0;
    return params;
}

using PreviewTerrainDone = std::function<void(bool, const AutoGridPreview::SegmentHeights&)>;

/// Flat terrain at terrainAmslM along every segment of path, three heights a segment
AutoGridPreview::SegmentHeights previewFlatHeights(const QList<QGeoCoordinate>& path, double terrainAmslM)
{
    AutoGridPreview::SegmentHeights heights;
    for (qsizetype i = 1; i < path.count(); i++) {
        heights.append({terrainAmslM, terrainAmslM, terrainAmslM});
    }
    return heights;
}

/// A terrain check that never answers, so availability (and the changed() count) stays as the test sets it
void previewHoldTerrainCheck(AutoGridPreview& preview)
{
    preview.setTerrainCheck([](const QList<QGeoCoordinate>&, PreviewTerrainDone) {});
}

/// Answers every terrain check at once: flat terrain at terrainAmslM (the terrain height at the path's first point)
void previewAnswerTerrainCheck(AutoGridPreview& preview, bool available, double terrainAmslM = qQNaN())
{
    preview.setTerrainCheck([available, terrainAmslM](const QList<QGeoCoordinate>& path, PreviewTerrainDone done) {
        done(available, available ? previewFlatHeights(path, terrainAmslM) : AutoGridPreview::SegmentHeights());
    });
}

void previewCompareToBuilder(const AutoGridPreview& preview, const AutoGridSurvey::Params& expectedParams)
{
    const AutoGridSurveyBuilder expected(expectedParams);
    QVERIFY(expected.ready());
    QVERIFY(preview.valid());
    QCOMPARE(preview.summary(), expected.summary());
    QCOMPARE(preview.laneCount(), expected.laneCount());
    QCOMPARE(preview.path(), expected.flightPath());

    const QList<MissionItem*> previewItems = preview.planItems();
    const QList<MissionItem*> expectedItems = expected.planItems();
    const auto deleteItems = qScopeGuard([&previewItems, &expectedItems]() {
        qDeleteAll(previewItems);
        qDeleteAll(expectedItems);
    });
    QCOMPARE(previewItems.count(), expectedItems.count());
    for (qsizetype i = 0; i < expectedItems.count(); i++) {
        QCOMPARE(previewItems[i]->command(), expectedItems[i]->command());
        QCOMPARE(previewItems[i]->param5(), expectedItems[i]->param5());
        QCOMPARE(previewItems[i]->param6(), expectedItems[i]->param6());
        QCOMPARE(previewItems[i]->param7(), expectedItems[i]->param7());
    }
}

/// The survey polygon reaches half a spacing past the cell, so a whole-lane depth D always holds D / s + 1 lanes
bool previewLanesFitDepth(const AutoGridPreview& preview)
{
    return preview.laneCount() == qRound(preview.depth() / preview.spacing()) + 1;
}

}  // namespace

void AutoGridPreviewTest::_startLatches()
{
    AutoGridPreview preview;
    previewHoldTerrainCheck(preview);
    QSignalSpy changedSpy(&preview, &AutoGridPreview::changed);
    const AutoGridSurvey::Params params = previewTestParams();

    preview.start(params, previewTestLimits);

    QVERIFY(changedSpy.count() >= 1);
    QVERIFY(preview.active());
    QVERIFY(!preview.confirmed());
    QCOMPARE(preview.origin(), params.origin);
    QCOMPARE(preview.params().headingDeg, params.headingDeg);
    QCOMPARE(preview.params().altitudeM, params.altitudeM);
    QCOMPARE(preview.width(), 100.0);
    QCOMPARE(preview.depth(), 100.0);
    QCOMPARE(preview.spacing(), 20.0);
    QVERIFY(previewLanesFitDepth(preview));
    QVERIFY(preview.error().isEmpty());
    QVERIFY(!preview.terrainFollow());
    QVERIFY(!preview.building());
    previewCompareToBuilder(preview, params);
    // The path is flown from the origin and ends back at it
    QCOMPARE(preview.path().first().value<QGeoCoordinate>(), params.origin);
    QCOMPARE(preview.path().last().value<QGeoCoordinate>(), params.origin);

    // The closed polygon Survey was given: ±W/2 at y = −s/2 and y = D + s/2, moved along y to put the lanes on the rows
    const QVariantList outline = preview.outline();
    QCOMPARE(outline.count(), 5);
    QCOMPARE(outline.first().value<QGeoCoordinate>(), outline.last().value<QGeoCoordinate>());
    const double shift = preview.builder()->laneShiftM();
    QVERIFY(std::abs(shift) <= 10.0);
    const QGeoCoordinate expectedCorners[] = {
        AutoGridSurvey::cellToCoordinate(params.origin, params.headingDeg, -50.0, -10.0 + shift),
        AutoGridSurvey::cellToCoordinate(params.origin, params.headingDeg, 50.0, -10.0 + shift),
        AutoGridSurvey::cellToCoordinate(params.origin, params.headingDeg, 50.0, 110.0 + shift),
        AutoGridSurvey::cellToCoordinate(params.origin, params.headingDeg, -50.0, 110.0 + shift),
    };
    for (int i = 0; i < 4; i++) {
        QCOMPARE(outline[i].value<QGeoCoordinate>(), expectedCorners[i]);
        QCOMPARE(outline[i].value<QGeoCoordinate>(), preview.builder()->polygon()[i]);
    }
}

void AutoGridPreviewTest::_confirmMessage()
{
    AutoGridPreview preview;
    previewHoldTerrainCheck(preview);
    preview.start(previewTestParams(), previewTestLimits);
    const QString summary = preview.summary();
    QVERIFY(summary.startsWith(QStringLiteral("100×100 m, 20 m lanes, ~")));
    QVERIFY(summary.endsWith(QStringLiteral(" min, alt 30 m")));

    QCOMPARE(preview.confirmMessage(), summary + QStringLiteral(". The cell and the path back must be clear.\n"
                                                                "Warning: detection is not running."));

    QSignalSpy changedSpy(&preview, &AutoGridPreview::changed);
    preview.setDetectionRunning(true);
    QCOMPARE(changedSpy.count(), 1);
    QCOMPARE(preview.confirmMessage(), summary + QStringLiteral(". The cell and the path back must be clear."));
}

void AutoGridPreviewTest::_adjustRebuilds()
{
    AutoGridPreview preview;
    previewHoldTerrainCheck(preview);
    AutoGridSurvey::Params expected = previewTestParams();
    preview.start(expected, previewTestLimits);
    const QString startSummary = preview.summary();
    QSignalSpy changedSpy(&preview, &AutoGridPreview::changed);

    preview.adjustWidth(1);
    expected.widthM = 120.0;
    QCOMPARE(preview.width(), 120.0);
    previewCompareToBuilder(preview, expected);
    QVERIFY(preview.summary().startsWith(QStringLiteral("120×100 m, 20 m lanes")));
    QVERIFY(preview.summary() != startSummary);
    QVERIFY(preview.confirmMessage().startsWith(preview.summary()));

    // Depth steps by one lane spacing
    preview.adjustDepth(-1);
    expected.depthM = 80.0;
    QCOMPARE(preview.depth(), 80.0);
    QVERIFY(previewLanesFitDepth(preview));
    previewCompareToBuilder(preview, expected);

    // A spacing change re-snaps the depth to whole lanes: 80 / 25 = 3.2 lanes, so 75 m
    preview.adjustSpacing(1);
    expected.spacingM = 25.0;
    expected.depthM = 75.0;
    QCOMPARE(preview.spacing(), 25.0);
    QCOMPARE(preview.depth(), 75.0);
    QVERIFY(previewLanesFitDepth(preview));
    previewCompareToBuilder(preview, expected);
    QVERIFY(preview.summary().startsWith(QStringLiteral("120×75 m, 25 m lanes")));

    QCOMPARE(changedSpy.count(), 3);
    // The latched pose never changes
    QCOMPARE(preview.params().origin, previewTestParams().origin);
    QCOMPARE(preview.params().headingDeg, previewTestParams().headingDeg);
    QCOMPARE(preview.params().altitudeM, previewTestParams().altitudeM);

    // A step that the limits swallow rebuilds nothing
    preview.start(expected, previewTestLimits);
    changedSpy.clear();
    preview.adjustWidth(100);
    QCOMPARE(preview.width(), 500.0);
    preview.adjustWidth(1);
    QCOMPARE(changedSpy.count(), 1);
}

void AutoGridPreviewTest::_clamping_data()
{
    QTest::addColumn<char>("field");  // 'W', 'D' or 's'
    QTest::addColumn<double>("width");
    QTest::addColumn<double>("depth");
    QTest::addColumn<double>("spacing");
    QTest::addColumn<int>("steps");
    QTest::addColumn<double>("expected");

    QTest::newRow("width +1") << 'W' << 100.0 << 100.0 << 20.0 << 1 << 120.0;
    QTest::newRow("width -2") << 'W' << 100.0 << 100.0 << 20.0 << -2 << 60.0;
    QTest::newRow("width at max") << 'W' << 500.0 << 100.0 << 20.0 << 1 << 500.0;
    QTest::newRow("width near max") << 'W' << 490.0 << 100.0 << 20.0 << 1 << 500.0;
    QTest::newRow("width at min") << 'W' << 10.0 << 100.0 << 20.0 << -1 << 10.0;
    QTest::newRow("width near min") << 'W' << 25.0 << 100.0 << 20.0 << -1 << 10.0;
    QTest::newRow("depth +1 lane") << 'D' << 100.0 << 100.0 << 20.0 << 1 << 120.0;
    QTest::newRow("depth -2 lanes") << 'D' << 100.0 << 100.0 << 20.0 << -2 << 60.0;
    QTest::newRow("depth at max") << 'D' << 100.0 << 500.0 << 20.0 << 1 << 500.0;
    QTest::newRow("depth at whole-lane max") << 'D' << 100.0 << 480.0 << 30.0 << 1 << 480.0;
    QTest::newRow("depth at one spacing") << 'D' << 100.0 << 20.0 << 20.0 << -1 << 20.0;
    QTest::newRow("depth at whole-lane min") << 'D' << 100.0 << 10.0 << 2.0 << -1 << 10.0;
    QTest::newRow("spacing +1") << 's' << 100.0 << 100.0 << 20.0 << 1 << 25.0;
    QTest::newRow("spacing at max") << 's' << 100.0 << 500.0 << 100.0 << 1 << 100.0;
    QTest::newRow("spacing near min") << 's' << 100.0 << 100.0 << 5.0 << -1 << 2.0;
    QTest::newRow("spacing at min") << 's' << 100.0 << 100.0 << 2.0 << -1 << 2.0;
}

void AutoGridPreviewTest::_clamping()
{
    QFETCH(char, field);
    QFETCH(double, width);
    QFETCH(double, depth);
    QFETCH(double, spacing);
    QFETCH(int, steps);
    QFETCH(double, expected);

    AutoGridSurvey::Params params = previewTestParams();
    params.widthM = width;
    params.depthM = depth;
    params.spacingM = spacing;
    AutoGridPreview preview;
    previewHoldTerrainCheck(preview);
    preview.start(params, previewTestLimits);
    QVERIFY(preview.valid());

    switch (field) {
        case 'W':
            preview.adjustWidth(steps);
            QCOMPARE(preview.width(), expected);
            break;
        case 'D':
            preview.adjustDepth(steps);
            QCOMPARE(preview.depth(), expected);
            break;
        default:
            preview.adjustSpacing(steps);
            QCOMPARE(preview.spacing(), expected);
            break;
    }
    // Depth stays a whole number of lane spacings
    QCOMPARE(std::fmod(preview.depth(), preview.spacing()), 0.0);
    QVERIFY(previewLanesFitDepth(preview));
    QVERIFY2(preview.valid(), qPrintable(preview.error()));
    // The values that weren't adjusted are unchanged
    QCOMPARE(preview.width(), (field == 'W') ? expected : width);
    QCOMPARE(preview.depth(), (field == 'D') ? expected : depth);
    QCOMPARE(preview.spacing(), (field == 's') ? expected : spacing);
}

void AutoGridPreviewTest::_depthSnapsToWholeLanes()
{
    // The brief's example: settings D = 90, s = 20 opens at 100 m
    AutoGridSurvey::Params params = previewTestParams();
    params.depthM = 90.0;
    AutoGridPreview preview;
    previewHoldTerrainCheck(preview);
    preview.start(params, previewTestLimits);
    QCOMPARE(preview.depth(), 100.0);
    QVERIFY(previewLanesFitDepth(preview));
    QVERIFY(preview.valid());

    // s 20 → 25 keeps 100 m; D + then adds one spacing
    preview.adjustSpacing(1);
    QCOMPARE(preview.spacing(), 25.0);
    QCOMPARE(preview.depth(), 100.0);
    QVERIFY(previewLanesFitDepth(preview));
    preview.adjustDepth(1);
    QCOMPARE(preview.depth(), 125.0);
    QVERIFY(previewLanesFitDepth(preview));

    // Nearest multiple: 85 / 20 = 4.25 lanes, so 80 m
    params.depthM = 85.0;
    preview.start(params, previewTestLimits);
    QCOMPARE(preview.depth(), 80.0);

    // Spacing above the settings' depth snaps to one spacing instead of an error
    params.depthM = 50.0;
    params.spacingM = 80.0;
    preview.start(params, previewTestLimits);
    QCOMPARE(preview.depth(), 80.0);
    QVERIFY(previewLanesFitDepth(preview));
    QVERIFY(preview.valid());

    // Within the settings' limits: the largest whole number of 30 m lanes in 500 m is 480 m
    params.depthM = 500.0;
    params.spacingM = 30.0;
    preview.start(params, previewTestLimits);
    QCOMPARE(preview.depth(), 480.0);
    QCOMPARE(preview.depthMax(), 480.0);
    // and the smallest at or above the 10 m minimum with 4 m lanes is 12 m
    params.depthM = 10.0;
    params.spacingM = 4.0;
    preview.start(params, previewTestLimits);
    QCOMPARE(preview.depth(), 12.0);
    QCOMPARE(preview.depthMin(), 12.0);
}

void AutoGridPreviewTest::_validationLimitsBlockStart()
{
    // Too long: 500 × 500 m with 20 m lanes is ~40 min
    AutoGridSurvey::Params params = previewTestParams();
    params.widthM = 500.0;
    params.depthM = 500.0;
    AutoGridPreview preview;
    previewHoldTerrainCheck(preview);
    preview.start(params, previewTestLimits);
    QVERIFY(!preview.valid());
    QVERIFY2(preview.error().startsWith(QStringLiteral("Grid would take about ")), qPrintable(preview.error()));
    QVERIFY(preview.error().contains(QStringLiteral("(limit 20 min)")));
    QVERIFY(preview.confirmMessage().startsWith(QStringLiteral("Can't start a grid: Grid would take about")));
    QVERIFY(!preview.requestConfirm());

    // Wider lanes bring it under 20 min, live
    preview.adjustSpacing(10);
    QCOMPARE(preview.spacing(), 70.0);
    QVERIFY2(preview.valid(), qPrintable(preview.error()));

    // Too low (latched at tap: no panel value fixes it)
    params = previewTestParams();
    params.altitudeM = 8.0;
    preview.start(params, previewTestLimits);
    QCOMPARE(preview.error(), QStringLiteral("Altitude must be at least 10 m to start a grid."));
    QVERIFY(!preview.requestConfirm());
}

void AutoGridPreviewTest::_stages()
{
    AutoGridPreview preview;
    QVERIFY(!preview.active());
    QVERIFY(!preview.requestConfirm());

    // Tap opens the editor
    preview.start(previewTestParams(), previewTestLimits);
    QVERIFY(preview.active());
    QVERIFY(preview.editing());
    QVERIFY(!preview.confirming());
    QVERIFY(!preview.confirmed());

    // Start grid opens the slider
    QVERIFY(preview.requestConfirm());
    QVERIFY(!preview.editing());
    QVERIFY(preview.confirming());
    QVERIFY(!preview.requestConfirm());

    preview.setConfirmed();
    QVERIFY(preview.active());
    QVERIFY(!preview.confirming());
    QVERIFY(preview.confirmed());

    preview.clear();
    QVERIFY(!preview.active());
    QVERIFY(!preview.confirmed());
    // A new tap starts in the editor again
    preview.start(previewTestParams(), previewTestLimits);
    QVERIFY(preview.editing());
}

void AutoGridPreviewTest::_movedTooFar_data()
{
    QTest::addColumn<double>("distanceM");
    QTest::addColumn<bool>("tooFar");

    QTest::newRow("not moved") << 0.0 << false;
    QTest::newRow("9.9 m") << 9.9 << false;
    QTest::newRow("10.1 m") << 10.1 << true;
    QTest::newRow("20 m") << 20.0 << true;
}

void AutoGridPreviewTest::_movedTooFar()
{
    QFETCH(double, distanceM);
    QFETCH(bool, tooFar);

    AutoGridPreview preview;
    const AutoGridSurvey::Params params = previewTestParams();
    preview.start(params, previewTestLimits);
    // Any direction counts, so not just along the heading
    QCOMPARE(preview.movedTooFar(params.origin.atDistanceAndAzimuth(distanceM, 250.0)), tooFar);
    QVERIFY(preview.movedTooFar(QGeoCoordinate()));
}

void AutoGridPreviewTest::_clear()
{
    AutoGridPreview preview;
    preview.start(previewTestParams(), previewTestLimits);
    QSignalSpy changedSpy(&preview, &AutoGridPreview::changed);

    preview.clear();
    QCOMPARE(changedSpy.count(), 1);
    QVERIFY(!preview.active());
    QVERIFY(!preview.valid());
    QVERIFY(preview.path().isEmpty());
    QVERIFY(preview.outline().isEmpty());
    QVERIFY(!preview.origin().isValid());
    QVERIFY(preview.confirmMessage().isEmpty());
    // Nothing was latched, so confirm would refuse
    QVERIFY(preview.movedTooFar(previewTestParams().origin));

    preview.adjustWidth(1);
    preview.clear();
    QCOMPARE(changedSpy.count(), 1);
    QVERIFY(!preview.active());
}

void AutoGridPreviewTest::_onlyEditorAdjusts()
{
    AutoGridPreview preview;
    preview.adjustWidth(1);
    QVERIFY(!preview.active());

    // The slider and confirm show and fly what was edited, so nothing changes after Start grid
    preview.start(previewTestParams(), previewTestLimits);
    QVERIFY(preview.requestConfirm());
    preview.adjustWidth(1);
    preview.adjustDepth(1);
    preview.adjustSpacing(1);
    previewCompareToBuilder(preview, previewTestParams());

    preview.setTerrainFollow(true);
    QVERIFY(!preview.terrainFollow());

    preview.setConfirmed();
    preview.adjustWidth(1);
    previewCompareToBuilder(preview, previewTestParams());
}

void AutoGridPreviewTest::_terrainCheckboxFollowsAvailability()
{
    // No terrain data for the grid (not downloaded, or offline): the box is greyed out and can't be turned on
    AutoGridPreview preview;
    previewAnswerTerrainCheck(preview, false);
    preview.start(previewTestParams(), previewTestLimits);
    QVERIFY(!preview.terrainAvailable());
    preview.setTerrainFollow(true);
    QVERIFY(!preview.terrainFollow());
    QVERIFY(preview.valid());

    // With terrain data it's offered, off by default
    previewAnswerTerrainCheck(preview, true);
    preview.start(previewTestParams(), previewTestLimits);
    QVERIFY(preview.terrainAvailable());
    QVERIFY(!preview.terrainFollow());
    preview.setTerrainFollow(true);
    QVERIFY(preview.terrainFollow());
    QCOMPARE(preview.params().terrainFollow, true);

    // Each tap starts with it off again
    preview.start(previewTestParams(), previewTestLimits);
    QVERIFY(!preview.terrainFollow());
}

void AutoGridPreviewTest::_terrainLostTurnsItOff()
{
    // The check is re-run for every rebuilt grid; the answers come when the test gives them
    QList<PreviewTerrainDone> pending;
    AutoGridPreview preview;
    preview.setTerrainCheck([&pending](const QList<QGeoCoordinate>& path, PreviewTerrainDone done) {
        QVERIFY(path.count() > 2);
        pending.append(std::move(done));
    });
    preview.start(previewTestParams(), previewTestLimits);
    QCOMPARE(pending.count(), 1);
    QVERIFY(!preview.terrainAvailable());
    pending.takeFirst()(true, {});
    QVERIFY(preview.terrainAvailable());

    preview.setTerrainFollow(true);
    QCOMPARE(pending.count(), 1);

    // A wider grid reaches past the downloaded terrain: following is switched off and the box greyed out
    preview.adjustWidth(5);
    QCOMPARE(pending.count(), 2);
    pending.takeLast()(false, {});
    QVERIFY(!preview.terrainAvailable());
    QVERIFY(!preview.terrainFollow());
    // A stale answer for an earlier grid changes nothing
    pending.takeFirst()(true, {});
    QVERIFY(!preview.terrainAvailable());
}

void AutoGridPreviewTest::_qgcTerrainQueryEnablesTerrain()
{
    // QGC's own query, answered by the unit-test terrain tiles: flat 10 m AMSL here
    AutoGridSurvey::Params params = previewTestParams();
    params.origin = UnitTestTerrainData::flat10Region.center();
    params.altitudeAmslM = 52.4;
    AutoGridPreview preview;
    preview.start(params, previewTestLimits);
    QVERIFY(!std::isfinite(preview.heightAboveGround()));
    QTRY_VERIFY_WITH_TIMEOUT(preview.terrainAvailable(), 10000);

    // The vehicle's height above ground at the tap: 52.4 m AMSL over 10 m terrain, to the metre
    QCOMPARE(preview.heightAboveGround(), 42.0);
}

void AutoGridPreviewTest::_terrainFollowingBuildsBeforeStart()
{
    AutoGridPreview preview;
    previewAnswerTerrainCheck(preview, true);
    preview.start(previewTestParams(), previewTestLimits);
    preview.setTerrainFollow(true);

    // Start grid waits for QGC's terrain heights
    QVERIFY(preview.building());
    QVERIFY(!preview.valid());
    QVERIFY(!preview.requestConfirm());
    QVERIFY(preview.planItems().isEmpty());
    QCOMPARE(preview.confirmMessage(), QStringLiteral("Getting terrain heights for the grid…"));
    QVERIFY(!preview.path().isEmpty());

    QTRY_VERIFY_WITH_TIMEOUT(!preview.building(), 10000);
    QVERIFY2(preview.valid(), qPrintable(preview.error()));
    QVERIFY(preview.summary().endsWith(QStringLiteral("alt 30 m above terrain")));
    QVERIFY(preview.requestConfirm());
}

void AutoGridPreviewTest::_terrainTimeoutBlocksStart()
{
    AutoGridPreview preview;
    previewAnswerTerrainCheck(preview, true);
    preview.setTerrainTimeoutMsecs(1);
    preview.start(previewTestParams(), previewTestLimits);
    preview.setTerrainFollow(true);

    QTRY_VERIFY_WITH_TIMEOUT(!preview.building(), 5000);
    QVERIFY(!preview.valid());
    QVERIFY(!preview.requestConfirm());
    QVERIFY2(preview.confirmMessage().startsWith(QStringLiteral("Can't start a grid: Terrain data isn't available")),
             qPrintable(preview.confirmMessage()));

    // Turning terrain following off makes it flyable again
    preview.setTerrainFollow(false);
    QVERIFY(preview.valid());
    QVERIFY(preview.requestConfirm());
}

void AutoGridPreviewTest::_speedRow()
{
    AutoGridPreview preview;
    previewHoldTerrainCheck(preview);
    AutoGridSurvey::Params params = previewTestParams();
    preview.start(params, previewTestLimits);
    QCOMPARE(preview.speed(), 6.0);
    QCOMPARE(preview.speedMin(), 1.0);
    QCOMPARE(preview.speedMax(), 12.0);
    const QString summary = preview.summary();

    // 1 m/s steps, live in the time, and into the mission start flight speed
    preview.adjustSpeed(2);
    QCOMPARE(preview.speed(), 8.0);
    QVERIFY(preview.summary() != summary);
    params.cruiseSpeedMS = 8.0;
    previewCompareToBuilder(preview, params);
    const QList<MissionItem*> items = preview.planItems();
    const auto deleteItems = qScopeGuard([&items]() { qDeleteAll(items); });
    const auto speedItem = std::find_if(items.cbegin(), items.cend(), [](const MissionItem* item) {
        return item->command() == MAV_CMD_DO_CHANGE_SPEED;
    });
    QVERIFY(speedItem != items.cend());
    QCOMPARE((*speedItem)->param2(), 8.0);

    // Clamped to 1 … MPC_XY_VEL_MAX, or 1 … 12 when the vehicle doesn't say
    preview.adjustSpeed(20);
    QCOMPARE(preview.speed(), 12.0);
    preview.adjustSpeed(-20);
    QCOMPARE(preview.speed(), 1.0);
    params = previewTestParams();
    params.maxSpeedMS = 8.0;
    preview.start(params, previewTestLimits);
    QCOMPARE(preview.speedMax(), 8.0);
    preview.adjustSpeed(5);
    QCOMPARE(preview.speed(), 8.0);
    params.maxSpeedMS = qQNaN();
    preview.start(params, previewTestLimits);
    QCOMPARE(preview.speedMax(), AutoGridPreview::DEFAULT_SPEED_MAX_MS);

    // Each tap starts from the settings value again, and the slider stage can't change it
    preview.start(previewTestParams(), previewTestLimits);
    QCOMPARE(preview.speed(), 6.0);
    QVERIFY(preview.requestConfirm());
    preview.adjustSpeed(1);
    QCOMPARE(preview.speed(), 6.0);
}

void AutoGridPreviewTest::_heightAboveGround()
{
    AutoGridSurvey::Params params = previewTestParams();
    params.altitudeAmslM = 500.0;
    AutoGridPreview preview;
    previewAnswerTerrainCheck(preview, true, 455.4);
    preview.start(params, previewTestLimits);

    // Filled in from the first terrain answer: AMSL at the tap minus the terrain at the origin, to the metre
    QCOMPARE(preview.heightAboveGround(), 45.0);
    QCOMPARE(preview.heightMin(), 10.0);
    // Without terrain following it isn't adjustable, and the relative altitude is flown
    preview.adjustHeightAboveGround(1);
    QCOMPARE(preview.heightAboveGround(), 45.0);
    QVERIFY(preview.summary().endsWith(QStringLiteral("alt 30 m")));

    // With terrain following it's Survey's distance to surface and the return waypoint's height above terrain
    preview.setTerrainFollow(true);
    QTRY_VERIFY_WITH_TIMEOUT(!preview.building(), 10000);
    QVERIFY2(preview.valid(), qPrintable(preview.error()));
    QVERIFY(preview.summary().endsWith(QStringLiteral("alt 45 m above terrain")));
    QCOMPARE(preview.builder()->survey()->cameraCalc()->distanceToSurface()->rawValue().toDouble(), 45.0);
    QCOMPARE(preview.builder()->returnItem()->altitude()->rawValue().toDouble(), 45.0);

    // 5 m steps, at least 10 m
    preview.adjustHeightAboveGround(1);
    QCOMPARE(preview.heightAboveGround(), 50.0);
    preview.adjustHeightAboveGround(-20);
    QCOMPARE(preview.heightAboveGround(), 10.0);
    preview.adjustHeightAboveGround(4);
    QCOMPARE(preview.heightAboveGround(), 30.0);

    // Filled in once per tap: later answers for edited grids don't overwrite the pilot's value
    previewAnswerTerrainCheck(preview, true, 100.0);
    preview.adjustWidth(1);
    QCOMPARE(preview.heightAboveGround(), 30.0);

    // A new tap fills it in again; with no AMSL altitude it starts from the relative altitude
    params.altitudeAmslM = qQNaN();
    preview.start(params, previewTestLimits);
    QCOMPARE(preview.heightAboveGround(), 30.0);

    // Below 10 m above ground it's shown, and blocks Start grid until raised
    params.altitudeAmslM = 108.0;
    preview.start(params, previewTestLimits);
    QCOMPARE(preview.heightAboveGround(), 8.0);
    QVERIFY(preview.terrainAvailable());
    preview.setTerrainFollow(true);
    QVERIFY(preview.terrainFollow());
    QVERIFY2(!preview.valid(), qPrintable(preview.summary()));
    QVERIFY(preview.error().startsWith(QStringLiteral("Height above ground must be at least 10 m")));
    QVERIFY(!preview.requestConfirm());
    preview.adjustHeightAboveGround(1);
    QCOMPARE(preview.heightAboveGround(), 13.0);
    QTRY_VERIFY_WITH_TIMEOUT(preview.valid(), 10000);
}

void AutoGridPreviewTest::_missionControllerForProfile()
{
    AutoGridPreview preview;
    previewHoldTerrainCheck(preview);
    QVERIFY(!preview.missionController());

    preview.start(previewTestParams(), previewTestLimits);
    QPointer<MissionController> first = preview.missionController();
    QVERIFY(first);
    QCOMPARE(first.data(), preview.builder()->planMasterController()->missionController());

    // A rebuild hands over a new plan; the old one goes only once the event loop runs, after QML has let go
    QSignalSpy changedSpy(&preview, &AutoGridPreview::changed);
    preview.adjustWidth(1);
    QCOMPARE(changedSpy.count(), 1);
    QVERIFY(preview.missionController() != first.data());
    QVERIFY(first);
    QTRY_VERIFY_WITH_TIMEOUT(!first, 5000);

    QPointer<MissionController> second = preview.missionController();
    preview.clear();
    QVERIFY(!preview.missionController());
    QVERIFY(second);
    QTRY_VERIFY_WITH_TIMEOUT(!second, 5000);
}

void AutoGridPreviewTest::_heightSoftMax()
{
    // Pre-filled at 110 m above ground (500 m AMSL over 390 m terrain)
    AutoGridSurvey::Params params = previewTestParams();
    params.altitudeAmslM = 500.0;
    AutoGridPreview preview;
    previewAnswerTerrainCheck(preview, true, 390.0);
    preview.start(params, previewTestLimits);
    QCOMPARE(preview.heightAboveGround(), 110.0);
    QCOMPARE(preview.heightSoftMax(), 120.0);
    QVERIFY(!preview.heightAboveSoftMax());

    // Only with terrain following
    preview.adjustHeightAboveGround(3);
    QVERIFY(!preview.heightAboveSoftMax());
    preview.setTerrainFollow(true);
    QTRY_VERIFY_WITH_TIMEOUT(preview.valid(), 10000);
    QVERIFY(!preview.heightAboveSoftMax());

    // At 120 m it's still normal; above it the warning is set, but nothing is clamped or refused
    preview.adjustHeightAboveGround(2);
    QCOMPARE(preview.heightAboveGround(), 120.0);
    QVERIFY(!preview.heightAboveSoftMax());
    preview.adjustHeightAboveGround(1);
    QCOMPARE(preview.heightAboveGround(), 125.0);
    QVERIFY(preview.heightAboveSoftMax());
    QTRY_VERIFY_WITH_TIMEOUT(preview.valid(), 10000);
    QVERIFY(preview.error().isEmpty());
    QVERIFY(preview.summary().endsWith(QStringLiteral("alt 125 m above terrain")));
    preview.adjustHeightAboveGround(20);
    QCOMPARE(preview.heightAboveGround(), 225.0);
    QVERIFY(preview.heightAboveSoftMax());
    QTRY_VERIFY_WITH_TIMEOUT(preview.valid(), 10000);
    QVERIFY(preview.requestConfirm());

    // Back at or below 120 m it clears; without terrain following it doesn't apply
    preview.start(params, previewTestLimits);
    preview.setTerrainFollow(true);
    preview.adjustHeightAboveGround(3);
    QVERIFY(preview.heightAboveSoftMax());
    preview.adjustHeightAboveGround(-1);
    QCOMPARE(preview.heightAboveGround(), 120.0);
    QVERIFY(!preview.heightAboveSoftMax());
    preview.adjustHeightAboveGround(1);
    preview.setTerrainFollow(false);
    QVERIFY(!preview.heightAboveSoftMax());
    preview.clear();
    QVERIFY(!preview.heightAboveSoftMax());
}

void AutoGridPreviewTest::init()
{
    UnitTest::init();
    _savedUnits.clear();
    for (Fact* const fact : previewUnitsFacts()) {
        _savedUnits.append(fact->rawValue());
    }
    // The expected strings in these tests are metric, whatever the machine's locale
    previewSetUnits(UnitsSettings::HorizontalDistanceUnitsMeters, UnitsSettings::VerticalDistanceUnitsMeters,
                    UnitsSettings::SpeedUnitsMetersPerSecond);
}

void AutoGridPreviewTest::cleanup()
{
    const QList<Fact*> facts = previewUnitsFacts();
    for (qsizetype i = 0; i < _savedUnits.count() && i < facts.count(); i++) {
        facts[i]->setRawValue(_savedUnits[i]);
    }
    UnitTest::cleanup();
}

void AutoGridPreviewTest::_displayUnits_data()
{
    QTest::addColumn<uint>("horizontal");
    QTest::addColumn<uint>("vertical");
    QTest::addColumn<uint>("speedUnit");
    QTest::addColumn<QString>("width");
    QTest::addColumn<QString>("widthAfterPlus");
    QTest::addColumn<QString>("depth");
    QTest::addColumn<QString>("spacing");
    QTest::addColumn<QString>("speed");
    QTest::addColumn<QString>("height");
    QTest::addColumn<QString>("summaryStart");
    QTest::addColumn<QString>("summaryEnd");
    QTest::addColumn<QString>("warning");

    constexpr uint hM = UnitsSettings::HorizontalDistanceUnitsMeters;
    constexpr uint hFt = UnitsSettings::HorizontalDistanceUnitsFeet;
    constexpr uint vM = UnitsSettings::VerticalDistanceUnitsMeters;
    constexpr uint vFt = UnitsSettings::VerticalDistanceUnitsFeet;
    const QString metricWarning = QStringLiteral("Above 120 m (400 ft): check the legal ceiling.");
    const QString feetWarning = QStringLiteral("Above 394 ft (120 m): check the legal ceiling.");

    // 100 × 100 m, 20 m lanes (6), 6 m/s, 30 m relative; height above ground 45 m (500 − 455 m)
    QTest::newRow("metric") << hM << vM << uint(UnitsSettings::SpeedUnitsMetersPerSecond) << "100 m" << "120 m"
                            << "100 m (6 lanes)" << "20 m" << "6.0 m/s (13 mph)" << "45 m" << "100×100 m, 20 m lanes, ~"
                            << " min, alt 30 m" << metricWarning;
    QTest::newRow("imperial") << hFt << vFt << uint(UnitsSettings::SpeedUnitsMilesPerHour) << "328 ft" << "394 ft"
                              << "328 ft (6 lanes)" << "66 ft" << "13.4 mph" << "148 ft"
                              << "328×328 ft, 66 ft lanes, ~" << " min, alt 98 ft" << feetWarning;
    QTest::newRow("ft/s") << hFt << vFt << uint(UnitsSettings::SpeedUnitsFeetPerSecond) << "328 ft" << "394 ft"
                          << "328 ft (6 lanes)" << "66 ft" << "19.7 ft/s (13 mph)" << "148 ft"
                          << "328×328 ft, 66 ft lanes, ~" << " min, alt 98 ft" << feetWarning;
    QTest::newRow("km/h, feet up") << hM << vFt << uint(UnitsSettings::SpeedUnitsKilometersPerHour) << "100 m"
                                   << "120 m" << "100 m (6 lanes)" << "20 m" << "21.6 km/h (13 mph)" << "148 ft"
                                   << "100×100 m, 20 m lanes, ~" << " min, alt 98 ft" << feetWarning;
    QTest::newRow("knots") << hM << vM << uint(UnitsSettings::SpeedUnitsKnots) << "100 m" << "120 m"
                           << "100 m (6 lanes)" << "20 m" << "11.7 kn (13 mph)" << "45 m" << "100×100 m, 20 m lanes, ~"
                           << " min, alt 30 m" << metricWarning;
}

void AutoGridPreviewTest::_displayUnits()
{
    QFETCH(uint, horizontal);
    QFETCH(uint, vertical);
    QFETCH(uint, speedUnit);
    QFETCH(QString, width);
    QFETCH(QString, widthAfterPlus);
    QFETCH(QString, depth);
    QFETCH(QString, spacing);
    QFETCH(QString, speed);
    QFETCH(QString, height);
    QFETCH(QString, summaryStart);
    QFETCH(QString, summaryEnd);
    QFETCH(QString, warning);

    // The metric plan, for comparing the mission after the units change
    AutoGridSurvey::Params params = previewTestParams();
    params.altitudeAmslM = 500.0;
    const AutoGridSurveyBuilder metric(params);
    QVERIFY(metric.ready());
    const QList<MissionItem*> metricItems = metric.planItems();
    const auto deleteMetric = qScopeGuard([&metricItems]() { qDeleteAll(metricItems); });

    previewSetUnits(horizontal, vertical, speedUnit);
    AutoGridPreview preview;
    previewAnswerTerrainCheck(preview, true, 455.0);
    preview.start(params, previewTestLimits);
    QVERIFY(preview.valid());

    QCOMPARE(preview.widthText(), width);
    QCOMPARE(preview.depthText(), depth);
    QCOMPARE(preview.spacingText(), spacing);
    QCOMPARE(preview.speedText(), speed);
    QCOMPARE(preview.heightText(), height);
    QCOMPARE(preview.heightWarning(), warning);
    const QString time = QString::number(metric.estimatedTimeS() / 60.0, 'f', 1);
    QCOMPARE(preview.summary(), summaryStart + time + summaryEnd);
    QVERIFY(preview.confirmMessage().startsWith(preview.summary() + QStringLiteral(". The cell")));
    // The builder's summary (the log line) stays metric
    QCOMPARE(preview.builder()->summary(), QStringLiteral("100×100 m, 20 m lanes, ~%1 min, alt 30 m").arg(time));

    // Internally SI: the same mission as with metric units
    const QList<MissionItem*> items = preview.planItems();
    const auto deleteItems = qScopeGuard([&items]() { qDeleteAll(items); });
    QCOMPARE(items.count(), metricItems.count());
    for (qsizetype i = 0; i < items.count(); i++) {
        QCOMPARE(items[i]->command(), metricItems[i]->command());
        QCOMPARE(items[i]->frame(), metricItems[i]->frame());
        QCOMPARE(items[i]->param1(), metricItems[i]->param1());
        QCOMPARE(items[i]->param2(), metricItems[i]->param2());
        QCOMPARE(items[i]->param5(), metricItems[i]->param5());
        QCOMPARE(items[i]->param6(), metricItems[i]->param6());
        QCOMPARE(items[i]->param7(), metricItems[i]->param7());
    }

    // The steps stay metric: Width + is 20 m in any units
    preview.adjustWidth(1);
    QCOMPARE(preview.width(), 120.0);
    QCOMPARE(preview.widthText(), widthAfterPlus);

    // Terrain following: the summary gives the height above ground
    preview.setTerrainFollow(true);
    QTRY_VERIFY_WITH_TIMEOUT(preview.valid(), 10000);
    QVERIFY2(preview.summary().endsWith(QStringLiteral("alt %1 above terrain").arg(height)),
             qPrintable(preview.summary()));
}

void AutoGridPreviewTest::_displayFollowsUnitsChange()
{
    AutoGridPreview preview;
    previewHoldTerrainCheck(preview);
    preview.start(previewTestParams(), previewTestLimits);
    QCOMPARE(preview.widthText(), QStringLiteral("100 m"));

    // A units change while the card is open updates its text
    QSignalSpy changedSpy(&preview, &AutoGridPreview::changed);
    previewSetUnits(UnitsSettings::HorizontalDistanceUnitsFeet, UnitsSettings::VerticalDistanceUnitsMeters,
                    UnitsSettings::SpeedUnitsMetersPerSecond);
    QVERIFY(changedSpy.count() >= 1);
    QCOMPARE(preview.widthText(), QStringLiteral("328 ft"));
    changedSpy.clear();
    previewSetUnits(UnitsSettings::HorizontalDistanceUnitsFeet, UnitsSettings::VerticalDistanceUnitsMeters,
                    UnitsSettings::SpeedUnitsMilesPerHour);
    QVERIFY(changedSpy.count() >= 1);
    QCOMPARE(preview.speedText(), QStringLiteral("13.4 mph"));
}

UT_REGISTER_TEST(AutoGridPreviewTest, TestLabel::Unit)

void AutoGridPreviewTest::_alongWidthSnapsToEvenLanes()
{
    // Change 9: lanes along the heading span the width, so it's an odd number of spacings (an even lane count, ending
    // at the tap row). The depth is the lane length and isn't snapped.
    AutoGridPreview preview;
    previewHoldTerrainCheck(preview);
    AutoGridSurvey::Params params = previewTestParams();
    params.laneDirection = AutoGridSurvey::LaneDirection::Along;
    params.widthM = 90.0;
    params.depthM = 90.0;
    preview.start(params, previewTestLimits);
    QVERIFY(preview.lanesAlong());
    QVERIFY2(preview.valid(), qPrintable(preview.error()));
    QCOMPARE(preview.width(), 100.0);
    QCOMPARE(preview.depth(), 90.0);
    QCOMPARE(preview.laneCount(), 6);
    QCOMPARE(preview.widthText(), QStringLiteral("100 m (6 lanes)"));
    QCOMPARE(preview.depthText(), QStringLiteral("90 m"));
    QVERIFY(preview.path().count() == 6 * 4 + 2);

    // The card's limits: 1 to 25 spacings at 20 m, both odd
    QCOMPARE(preview.widthMin(), 20.0);
    QCOMPARE(preview.widthMax(), 500.0);
    QCOMPARE(preview.depthMin(), 10.0);
    QCOMPARE(preview.depthMax(), 500.0);
    QCOMPARE(preview.spacingMax(), 100.0);

    // Width steps by two spacings, depth by WIDTH_STEP_M
    preview.adjustWidth(1);
    QCOMPARE(preview.width(), 140.0);
    QCOMPARE(preview.laneCount(), 8);
    QCOMPARE(preview.widthText(), QStringLiteral("140 m (8 lanes)"));
    preview.adjustWidth(-10);
    QCOMPARE(preview.width(), 20.0);
    QCOMPARE(preview.laneCount(), 2);
    preview.adjustWidth(2);
    QCOMPARE(preview.width(), 100.0);
    preview.adjustDepth(1);
    QCOMPARE(preview.depth(), 110.0);

    // A spacing change re-snaps the width to the nearest odd number of spacings: 100 / 25 = 4 → 5
    preview.adjustSpacing(1);
    QCOMPARE(preview.spacing(), 25.0);
    QCOMPARE(preview.width(), 125.0);
    QCOMPARE(preview.depth(), 110.0);
    QCOMPARE(preview.laneCount(), 6);
    QCOMPARE(preview.widthMax(), 475.0);
    // The card's smallest spacing, and every snapped width in between, keeps an even lane count
    for (int step = 0; step < 6; step++) {
        preview.adjustSpacing(-1);
        const double gaps = preview.width() / preview.spacing();
        QVERIFY2(std::abs(gaps - std::round(gaps)) < 1e-9 && (qRound(gaps) % 2 == 1),
                 qPrintable(QStringLiteral("W %1 s %2").arg(preview.width()).arg(preview.spacing())));
    }
    QCOMPARE(preview.spacing(), 2.0);
    QCOMPARE(preview.widthMin(), 10.0);
}

void AutoGridPreviewTest::_laneDirectionToggle()
{
    AutoGridPreview preview;
    previewHoldTerrainCheck(preview);
    AutoGridSurvey::Params params = previewTestParams();
    params.laneDirection = AutoGridSurvey::LaneDirection::Along;
    params.widthM = 100.0;
    params.depthM = 90.0;
    preview.start(params, previewTestLimits);
    QCOMPARE(preview.depth(), 90.0);

    // Across: the lane count moves to the depth, which is snapped to whole lanes; the width steps by WIDTH_STEP_M
    QSignalSpy changed(&preview, &AutoGridPreview::changed);
    preview.setLanesAlong(false);
    QVERIFY(!changed.isEmpty());
    QVERIFY(!preview.lanesAlong());
    QCOMPARE(preview.params().laneDirection, AutoGridSurvey::LaneDirection::Across);
    QCOMPARE(preview.depth(), 100.0);
    QCOMPARE(preview.depthText(), QStringLiteral("100 m (6 lanes)"));
    QCOMPARE(preview.widthText(), QStringLiteral("100 m"));
    QVERIFY(preview.builder()->leadInItem());
    preview.adjustWidth(1);
    QCOMPARE(preview.width(), 120.0);

    // Back along: the width is snapped again, 120 / 20 = 6 → 7 spacings
    preview.setLanesAlong(true);
    QVERIFY(preview.lanesAlong());
    QCOMPARE(preview.width(), 140.0);
    QVERIFY(!preview.builder()->leadInItem());
    QVERIFY(preview.valid());

    // Only the editor changes it
    QVERIFY(preview.requestConfirm());
    preview.setLanesAlong(false);
    QVERIFY(preview.lanesAlong());

    // Each tap starts from the latched value again
    preview.start(params, previewTestLimits);
    QVERIFY(preview.lanesAlong());
    params.laneDirection = AutoGridSurvey::LaneDirection::Across;
    preview.start(params, previewTestLimits);
    QVERIFY(!preview.lanesAlong());
}

void AutoGridPreviewTest::_lowestClearanceMaths()
{
    // Two 100 m legs east of 47° N; the plan climbs from 100 m to 140 m AMSL over the first leg, then holds
    const QGeoCoordinate a(47.0, 8.0);
    const QGeoCoordinate b = a.atDistanceAndAzimuth(100.0, 90.0);
    const QGeoCoordinate c = b.atDistanceAndAzimuth(100.0, 90.0);
    const QList<QGeoCoordinate> path{a, b, c};
    const QList<QGeoCoordinate> planned{QGeoCoordinate(a.latitude(), a.longitude(), 100.0),
                                        QGeoCoordinate(b.latitude(), b.longitude(), 140.0),
                                        QGeoCoordinate(c.latitude(), c.longitude(), 140.0)};
    // Terrain 90 m, except 125 m halfway along the first leg (the plan is at 120 m there) and 130 m along the second
    const AutoGridPreview::SegmentHeights heights{{90.0, 125.0, 90.0}, {90.0, 90.0, 130.0, 90.0}};
    QVERIFY(std::abs(AutoGridPreview::lowestClearanceM(path, heights, planned) - (-5.0)) < 0.01);
    const AutoGridPreview::SegmentHeights lower{{90.0, 100.0, 90.0}, {90.0, 90.0, 130.0, 90.0}};
    QVERIFY(std::abs(AutoGridPreview::lowestClearanceM(path, lower, planned) - 10.0) < 0.01);

    // Anything missing: unknown
    QVERIFY(std::isnan(AutoGridPreview::lowestClearanceM(path, {{90.0, 90.0}}, planned)));
    QVERIFY(std::isnan(AutoGridPreview::lowestClearanceM(path, heights, {})));
    QList<QGeoCoordinate> noAltitude = planned;
    noAltitude[1].setAltitude(qQNaN());
    QVERIFY(std::isnan(AutoGridPreview::lowestClearanceM(path, heights, noAltitude)));
}

void AutoGridPreviewTest::_clearance_data()
{
    QTest::addColumn<bool>("along");
    QTest::addColumn<double>("terrainAmsl");
    QTest::addColumn<bool>("low");
    QTest::addColumn<QString>("text");

    const QString low = QStringLiteral(". Low clearance over terrain: check the path");
    // The grid flies at the tap's AMSL altitude, 100 m: home AMSL 70 m + 30 m relative
    QTest::newRow("along 20 m") << true << 80.0 << false << QStringLiteral("Lowest clearance 20 m");
    QTest::newRow("along 19.9 m") << true << 80.1 << true << (QStringLiteral("Lowest clearance 19 m") + low);
    QTest::newRow("along 70 m") << true << 30.0 << false << QStringLiteral("Lowest clearance 70 m");
    QTest::newRow("along -5 m") << true << 105.0 << true << (QStringLiteral("Lowest clearance -5 m") + low);
    QTest::newRow("across 20 m") << false << 80.0 << false << QStringLiteral("Lowest clearance 20 m");
    QTest::newRow("across 19.9 m") << false << 80.1 << true << (QStringLiteral("Lowest clearance 19 m") + low);
}

void AutoGridPreviewTest::_clearance()
{
    QFETCH(bool, along);
    QFETCH(double, terrainAmsl);
    QFETCH(bool, low);
    QFETCH(QString, text);

    AutoGridPreview preview;
    previewAnswerTerrainCheck(preview, true, terrainAmsl);
    AutoGridSurvey::Params params = previewTestParams();
    params.laneDirection = along ? AutoGridSurvey::LaneDirection::Along : AutoGridSurvey::LaneDirection::Across;
    params.altitudeAmslM = 100.0;
    preview.start(params, previewTestLimits);

    QVERIFY(preview.terrainAvailable());
    QVERIFY(!preview.terrainChecking());
    QVERIFY(!preview.terrainUnavailable());
    QVERIFY(preview.terrainUnavailableText().isEmpty());
    QVERIFY(std::abs(preview.lowestClearance() - (100.0 - terrainAmsl)) < 1e-6);
    QCOMPARE(preview.clearanceLow(), low);
    QCOMPARE(preview.clearanceText(), text);
    QCOMPARE(AutoGridPreview::MIN_TERRAIN_CLEARANCE_M, 20.0);

    // A warning only: Start grid stays enabled
    QVERIFY(preview.valid());
    QVERIFY(preview.requestConfirm());

    // In the app's vertical unit, rounded down: 20 m = 65.6 ft
    if (terrainAmsl == 80.0) {
        previewSetUnits(UnitsSettings::HorizontalDistanceUnitsFeet, UnitsSettings::VerticalDistanceUnitsFeet,
                        UnitsSettings::SpeedUnitsMetersPerSecond);
        QCOMPARE(preview.clearanceText(), QStringLiteral("Lowest clearance 65 ft"));
    }
}

void AutoGridPreviewTest::_clearanceIncludesLegsOutAndBack()
{
    // Terrain 50 m everywhere except a 90 m ridge in the middle of one segment of the path: the leg out from the tap
    // point (the first segment) or the leg back to it (the last). The grid flies at 100 m AMSL.
    for (const bool along : {true, false}) {
        for (const bool legOut : {true, false}) {
            AutoGridPreview preview;
            preview.setTerrainCheck([legOut](const QList<QGeoCoordinate>& path, PreviewTerrainDone done) {
                AutoGridPreview::SegmentHeights heights = previewFlatHeights(path, 50.0);
                heights[legOut ? 0 : heights.count() - 1][1] = 90.0;
                done(true, heights);
            });
            AutoGridSurvey::Params params = previewTestParams();
            params.laneDirection = along ? AutoGridSurvey::LaneDirection::Along : AutoGridSurvey::LaneDirection::Across;
            params.altitudeAmslM = 100.0;
            preview.start(params, previewTestLimits);
            QVERIFY(std::abs(preview.lowestClearance() - 10.0) < 1e-6);
            QVERIFY(preview.clearanceLow());
            QVERIFY(preview.valid());
        }
    }
}

void AutoGridPreviewTest::_clearanceWithQgcTerrain()
{
    // QGC's own query, answered by the unit-test terrain tiles: flat 10 m AMSL. The vehicle is at 52.4 m AMSL, 30 m
    // above home.
    AutoGridSurvey::Params params = previewTestParams();
    params.laneDirection = AutoGridSurvey::LaneDirection::Along;
    params.origin = UnitTestTerrainData::flat10Region.center();
    params.altitudeAmslM = 52.4;
    AutoGridPreview preview;
    preview.start(params, previewTestLimits);
    QTRY_VERIFY_WITH_TIMEOUT(preview.terrainAvailable(), 10000);
    QVERIFY(!preview.terrainChecking());

    // Terrain following off: the whole path at 52.4 m AMSL
    QVERIFY(std::abs(preview.lowestClearance() - 42.4) < 0.01);
    QCOMPARE(preview.clearanceText(), QStringLiteral("Lowest clearance 42 m"));

    // On: 42 m above the terrain (the vehicle's height there, to the metre), from the vehicle's 52.4 m at the tap
    preview.setTerrainFollow(true);
    QTRY_VERIFY_WITH_TIMEOUT(preview.valid() && preview.terrainAvailable() && !preview.terrainChecking(), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(std::isfinite(preview.lowestClearance()), 10000);
    QVERIFY2(std::abs(preview.lowestClearance() - 42.0) < 0.01, qPrintable(QString::number(preview.lowestClearance())));
    QCOMPARE(preview.clearanceText(), QStringLiteral("Lowest clearance 42 m"));
    QVERIFY(!preview.clearanceLow());

    // The profile has the plan's MissionController whichever way
    QVERIFY(preview.missionController());
}

void AutoGridPreviewTest::_terrainUnavailableWarning()
{
    // No terrain data: the warning gives the grid's planned AMSL altitude, and Start grid stays enabled
    AutoGridPreview preview;
    previewAnswerTerrainCheck(preview, false);
    AutoGridSurvey::Params params = previewTestParams();
    params.laneDirection = AutoGridSurvey::LaneDirection::Along;
    params.altitudeAmslM = 517.4;
    preview.start(params, previewTestLimits);
    QVERIFY(preview.terrainUnavailable());
    QVERIFY(!preview.terrainAvailable());
    QVERIFY(preview.clearanceText().isEmpty());
    QCOMPARE(preview.terrainUnavailableText(),
             QStringLiteral("Terrain data unavailable. Make sure the whole flight path clears terrain at 517 m MSL."));
    QVERIFY(preview.valid());
    previewSetUnits(UnitsSettings::HorizontalDistanceUnitsFeet, UnitsSettings::VerticalDistanceUnitsFeet,
                    UnitsSettings::SpeedUnitsMetersPerSecond);
    QCOMPARE(
        preview.terrainUnavailableText(),
        QStringLiteral("Terrain data unavailable. Make sure the whole flight path clears terrain at 1698 ft MSL."));
    previewSetUnits(UnitsSettings::HorizontalDistanceUnitsMeters, UnitsSettings::VerticalDistanceUnitsMeters,
                    UnitsSettings::SpeedUnitsMetersPerSecond);

    // No answer within the terrain timeout counts as no data
    AutoGridPreview timed;
    previewHoldTerrainCheck(timed);
    timed.setTerrainTimeoutMsecs(50);
    timed.start(params, previewTestLimits);
    QVERIFY(timed.terrainChecking());
    QVERIFY(timed.terrainUnavailableText().isEmpty());
    QVERIFY(timed.valid());
    QTRY_VERIFY_WITH_TIMEOUT(timed.terrainUnavailable(), 5000);
    QVERIFY(!timed.terrainChecking());
    QCOMPARE(timed.terrainUnavailableText(),
             QStringLiteral("Terrain data unavailable. Make sure the whole flight path clears terrain at 517 m MSL."));
    QVERIFY(timed.valid());
    QVERIFY(timed.requestConfirm());

    // Without the vehicle's AMSL altitude there's no number to give, and no clearance
    params.altitudeAmslM = qQNaN();
    preview.start(params, previewTestLimits);
    QCOMPARE(preview.terrainUnavailableText(),
             QStringLiteral("Terrain data unavailable. Make sure the whole flight path clears terrain."));
    previewAnswerTerrainCheck(preview, true, 10.0);
    preview.start(params, previewTestLimits);
    QVERIFY(std::isnan(preview.lowestClearance()));
    QCOMPARE(preview.clearanceText(),
             QStringLiteral("Lowest clearance unknown: the vehicle's altitude above sea level isn't known."));
    QVERIFY(preview.valid());
}
