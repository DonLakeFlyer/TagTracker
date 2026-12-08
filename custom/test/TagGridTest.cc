#include "TagGridTest.h"

#include <cmath>
#include <memory>

#include <QtCore/QHash>
#include <QtCore/QScopeGuard>
#include <QtCore/QSettings>
#include <QtCore/QtMath>
#include <QtTest/QTest>

#include "AutoGridSurveyBuilder.h"
#include "CameraCalc.h"
#include "CustomPlugin.h"
#include "CustomSettings.h"
#include "MAVLinkLib.h"
#include "MissionController.h"
#include "PlanMasterController.h"
#include "QGCMapPolygon.h"
#include "QmlObjectListModel.h"
#include "SettingsManager.h"
#include "SimpleMissionItem.h"
#include "TagGridItem.h"
#include "TerrainTest.h"
#include "UnitsSettings.h"

namespace {

const QGeoCoordinate tagGridTestOrigin(47.3977, 8.5456);

/// An offline Plan-view plan with its home set, as the Plan view has before a template can be picked
std::unique_ptr<PlanMasterController> tagGridTestPlan(const QGeoCoordinate& home = tagGridTestOrigin)
{
    auto plan = std::make_unique<PlanMasterController>();
    plan->setFlyView(false);
    plan->start();
    plan->missionController()->setHomePosition(home);
    return plan;
}

using TagGridTestTerrainDone = std::function<void(bool, const TagGridItem::SegmentHeights&)>;

/// Flat terrain at terrainAmslM along every segment of path, three heights a segment
TagGridItem::SegmentHeights tagGridTestFlatHeights(const QList<QGeoCoordinate>& path, double terrainAmslM)
{
    TagGridItem::SegmentHeights heights;
    for (qsizetype i = 1; i < path.count(); i++) {
        heights.append({terrainAmslM, terrainAmslM, terrainAmslM});
    }
    return heights;
}

/// A tag grid item in the plan, its terrain query replaced, not yet created
TagGridItem* tagGridTestItem(PlanMasterController* plan, TagGridItem::TerrainQuery terrainQuery)
{
    auto* const item = qobject_cast<TagGridItem*>(
        plan->missionController()->insertComplexMissionItem(TagGridItem::itemName, tagGridTestOrigin, -1));
    if (item) {
        item->setTerrainQuery(std::move(terrainQuery));
    }
    return item;
}

/// Answers every terrain query at once: flat terrain at terrainAmslM, or no data
TagGridItem::TerrainQuery tagGridTestAnswer(bool success, double terrainAmslM)
{
    return [success, terrainAmslM](const QList<QGeoCoordinate>& path, TagGridTestTerrainDone done) {
        done(success, success ? tagGridTestFlatHeights(path, terrainAmslM) : TagGridItem::SegmentHeights());
    };
}

/// The grid's waypoints and Survey's altitude are relative, or above terrain
bool tagGridTestBuiltWithTerrain(TagGridItem* item)
{
    return item->cameraCalc()->distanceMode() == QGroundControlQmlGlobal::AltitudeFrameCalcAboveTerrain &&
           item->builder().returnItem()->altitudeFrame() == QGroundControlQmlGlobal::AltitudeFrameCalcAboveTerrain;
}

bool tagGridTestBuiltRelative(TagGridItem* item)
{
    return item->cameraCalc()->distanceMode() == QGroundControlQmlGlobal::AltitudeFrameRelative &&
           item->builder().returnItem()->altitudeFrame() == QGroundControlQmlGlobal::AltitudeFrameRelative;
}

/// The box as QML's FactCheckBoxSlider shows it: unchecked only for exactly false
bool tagGridTestBoxTicked(TagGridItem* item)
{
    const QVariant value = item->terrainFollow()->cookedValue();
    return !((value.typeId() == QMetaType::Bool) && !value.toBool());
}

void tagGridTestSetUnits(bool feet)
{
    UnitsSettings* const units = SettingsManager::instance()->unitsSettings();
    units->horizontalDistanceUnits()->setRawValue(feet ? UnitsSettings::HorizontalDistanceUnitsFeet
                                                       : UnitsSettings::HorizontalDistanceUnitsMeters);
    units->verticalDistanceUnits()->setRawValue(feet ? UnitsSettings::VerticalDistanceUnitsFeet
                                                     : UnitsSettings::VerticalDistanceUnitsMeters);
}

/// Metric units until it goes out of scope, then the units as they were
auto tagGridTestMetricUnits()
{
    UnitsSettings* const units = SettingsManager::instance()->unitsSettings();
    const QVariant horizontal = units->horizontalDistanceUnits()->rawValue();
    const QVariant vertical = units->verticalDistanceUnits()->rawValue();
    tagGridTestSetUnits(false);
    return qScopeGuard([units, horizontal, vertical]() {
        units->horizontalDistanceUnits()->setRawValue(horizontal);
        units->verticalDistanceUnits()->setRawValue(vertical);
    });
}

AutoGridSurvey::Params tagGridTestGridParams()
{
    AutoGridSurvey::Params params;  // the settings' defaults: lanes along, 100 × 100 m, 20 m lanes
    params.origin = tagGridTestOrigin;
    params.headingDeg = 37.5;
    params.altitudeM = 30.0;
    return params;
}

TagGridItem* tagGridTestDetailedItem(PlanMasterController* plan)
{
    auto* const item = qobject_cast<TagGridItem*>(
        plan->missionController()->insertComplexMissionItem(TagGridItem::itemName, tagGridTestOrigin, -1));
    if (item) {
        item->createGrid(tagGridTestGridParams());
    }
    return item;
}

QHash<QString, QVariant> tagGridTestSurveyDefaults()
{
    QSettings settings;
    settings.beginGroup(QString::fromLatin1(SurveyComplexItem::settingsGroup));
    QHash<QString, QVariant> values;
    for (const QString& key : settings.allKeys()) {
        values.insert(key, settings.value(key));
    }
    return values;
}

}  // namespace

void TagGridTest::_normalizeHeading_data()
{
    QTest::addColumn<double>("heading");
    QTest::addColumn<double>("expected");

    QTest::newRow("-0.4") << -0.4 << 359.6;
    QTest::newRow("360") << 360.0 << 0.0;
    QTest::newRow("0") << 0.0 << 0.0;
    QTest::newRow("359.9") << 359.9 << 359.9;
    QTest::newRow("725") << 725.0 << 5.0;
    QTest::newRow("-360") << -360.0 << 0.0;
    QTest::newRow("tiny negative") << -1e-15 << 0.0;
}

void TagGridTest::_normalizeHeading()
{
    QFETCH(double, heading);
    QFETCH(double, expected);

    const double normalized = CustomPlugin::normalizeHeading(heading);
    QVERIFY((normalized >= 0.0) && (normalized < 360.0));
    QVERIFY2(std::abs(normalized - expected) < 1e-9, qPrintable(QString::number(normalized, 'g', 17)));
}

void TagGridTest::_unroundedYaw()
{
    // QGC's heading() Fact is the yaw truncated to whole degrees, for display. The grid uses the yaw itself, worked
    // out from ATTITUDE or ATTITUDE_QUATERNION as QGC does.
    const auto attitude = [](double yawDeg) {
        mavlink_message_t message{};
        (void) mavlink_msg_attitude_pack_chan(1, MAV_COMP_ID_AUTOPILOT1, 0, &message, 0, 0.0f, 0.0f,
                                              static_cast<float>(qDegreesToRadians(yawDeg)), 0.0f, 0.0f, 0.0f);
        return message;
    };
    const auto quaternion = [](double yawDeg) {
        float q[4];
        mavlink_euler_to_quaternion(0.0f, 0.0f, static_cast<float>(qDegreesToRadians(yawDeg)), q);
        const float reprOffset[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        mavlink_message_t message{};
        (void) mavlink_msg_attitude_quaternion_pack_chan(1, MAV_COMP_ID_AUTOPILOT1, 0, &message, 0, q[0], q[1], q[2],
                                                         q[3], 0.0f, 0.0f, 0.0f, reprOffset);
        return message;
    };
    for (const double yawDeg : {90.7, 359.6, 0.3, 180.0}) {
        QVERIFY2(std::abs(CustomPlugin::unroundedYawDeg(attitude(yawDeg)) - yawDeg) < 1e-3,
                 qPrintable(QString::number(yawDeg)));
        QVERIFY2(std::abs(CustomPlugin::unroundedYawDeg(quaternion(yawDeg)) - yawDeg) < 1e-3,
                 qPrintable(QString::number(yawDeg)));
    }
    // ATTITUDE gives −0.4° for 359.6°: normalised to [0, 360)
    QVERIFY(std::abs(CustomPlugin::unroundedYawDeg(attitude(-0.4)) - 359.6) < 1e-3);
    mavlink_message_t heartbeat{};
    (void) mavlink_msg_heartbeat_pack_chan(1, MAV_COMP_ID_AUTOPILOT1, 0, &heartbeat, MAV_TYPE_QUADROTOR,
                                           MAV_AUTOPILOT_PX4, 0, 0, MAV_STATE_ACTIVE);
    QVERIFY(std::isnan(CustomPlugin::unroundedYawDeg(heartbeat)));
}

void TagGridTest::_snapLaneSpan_data()
{
    QTest::addColumn<bool>("along");
    QTest::addColumn<double>("width");
    QTest::addColumn<double>("depth");
    QTest::addColumn<double>("spacing");
    QTest::addColumn<double>("expectedWidth");
    QTest::addColumn<double>("expectedDepth");

    // Along the heading the width is an odd number of lane spacings (an even lane count); the depth is left alone
    QTest::newRow("along, already odd") << true << 100.0 << 95.0 << 20.0 << 100.0 << 95.0;
    QTest::newRow("along, nearest odd") << true << 90.0 << 100.0 << 20.0 << 100.0 << 100.0;
    QTest::newRow("along, even goes up") << true << 80.0 << 100.0 << 20.0 << 100.0 << 100.0;
    QTest::newRow("along, at least one spacing") << true << 10.0 << 100.0 << 20.0 << 20.0 << 100.0;
    QTest::newRow("along, odd within the maximum") << true << 500.0 << 100.0 << 50.0 << 450.0 << 100.0;
    // Across it the depth is a whole number of lane spacings; the width is left alone
    QTest::newRow("across, already whole") << false << 95.0 << 125.0 << 25.0 << 95.0 << 125.0;
    QTest::newRow("across, nearest whole") << false << 100.0 << 90.0 << 20.0 << 100.0 << 100.0;
    QTest::newRow("across, at least one spacing") << false << 100.0 << 5.0 << 20.0 << 100.0 << 20.0;
    QTest::newRow("across, whole within the maximum") << false << 100.0 << 500.0 << 30.0 << 100.0 << 480.0;
}

void TagGridTest::_snapLaneSpan()
{
    QFETCH(bool, along);
    QFETCH(double, width);
    QFETCH(double, depth);
    QFETCH(double, spacing);
    QFETCH(double, expectedWidth);
    QFETCH(double, expectedDepth);

    AutoGridSurvey::Params params;
    params.laneDirection = along ? AutoGridSurvey::LaneDirection::Along : AutoGridSurvey::LaneDirection::Across;
    params.widthM = width;
    params.depthM = depth;
    params.spacingM = spacing;
    AutoGridSurvey::snapLaneSpan(params, {.widthMin = 10.0, .widthMax = 500.0, .depthMin = 10.0, .depthMax = 500.0});

    QCOMPARE(params.widthM, expectedWidth);
    QCOMPARE(params.depthM, expectedDepth);
}

void TagGridTest::_gridFollowsEdits()
{
    const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan();
    QmlObjectListModel* const visualItems = plan->missionController()->visualItems();
    TagGridItem* const item = tagGridTestDetailedItem(plan.get());
    QVERIFY(item);

    // Lanes along the heading: the survey, then the waypoint back at the origin
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));
    QCOMPARE(item->laneCount(), 6);
    QCOMPARE(visualItems->count(), 3);
    QCOMPARE(visualItems->get(1), item);
    QCOMPARE(visualItems->value<SimpleMissionItem*>(2), item->builder().returnItem());
    QCOMPARE(plan->missionController()->readyForSaveState(), int(VisualMissionItem::ReadyForSave));

    // Across it: a lead-in before the survey and a lead-out after it, replacing the earlier return waypoint
    item->laneDirection()->setRawValue(CustomSettings::GridLanesAcross);
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));
    QCOMPARE(visualItems->count(), 5);
    QCOMPARE(visualItems->value<SimpleMissionItem*>(1), item->builder().leadInItem());
    QCOMPARE(visualItems->get(2), item);
    QCOMPARE(visualItems->value<SimpleMissionItem*>(3), item->builder().leadOutItem());
    QCOMPARE(visualItems->value<SimpleMissionItem*>(4), item->builder().returnItem());

    // Back along it, a width which isn't whole lanes snaps to an even lane count
    item->laneDirection()->setRawValue(CustomSettings::GridLanesAlong);
    item->width()->setRawValue(50.0);
    QCOMPARE(item->width()->rawValue().toDouble(), 60.0);
    QCOMPARE(item->laneCount(), 4);
    QCOMPARE(visualItems->count(), 3);
    QCOMPARE(item->cameraCalc()->adjustedFootprintSide()->rawValue().toDouble(), 20.0);
}

void TagGridTest::_invalidGridCantBeUploaded()
{
    const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan();
    MissionController* const missionController = plan->missionController();
    TagGridItem* const item = tagGridTestDetailedItem(plan.get());
    QVERIFY(item);
    QCOMPARE(missionController->readyForSaveState(), int(VisualMissionItem::ReadyForSave));

    // Faster than the vehicle's maximum speed
    AutoGridSurvey::Params params = tagGridTestGridParams();
    params.maxSpeedMS = 5.0;
    item->createGrid(params);

    QVERIFY(!item->gridError().isEmpty());
    QVERIFY(!item->surveyAreaPolygon()->isValid());
    QCOMPARE(missionController->visualItems()->count(), 2);
    QCOMPARE(missionController->readyForSaveState(), int(VisualMissionItem::NotReadyForSaveData));

    item->cruiseSpeed()->setRawValue(4.0);
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));
    QCOMPARE(missionController->visualItems()->count(), 3);
    QCOMPARE(missionController->readyForSaveState(), int(VisualMissionItem::ReadyForSave));
}

void TagGridTest::_surveyDefaultsKept()
{
    // The Plan view's remembered Survey options, as a user might have left them
    QSettings settings;
    settings.beginGroup(QString::fromLatin1(SurveyComplexItem::settingsGroup));
    const QHash<QString, QVariant> original = tagGridTestSurveyDefaults();
    const auto restoreOriginal = qScopeGuard([&settings, &original]() {
        settings.remove(QString());
        for (auto it = original.cbegin(); it != original.cend(); ++it) {
            settings.setValue(it.key(), it.value());
        }
    });
    settings.remove(QString());
    settings.setValue(QStringLiteral("GridAngle"), 12.5);
    settings.setValue(QStringLiteral("AdjustedFootprintSide"), 7.0);
    settings.setValue(QStringLiteral("DistanceToSurface"), 44.0);
    settings.setValue(QStringLiteral("CameraName"), QStringLiteral("Some camera"));
    const QHash<QString, QVariant> userDefaults = tagGridTestSurveyDefaults();

    const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan();
    TagGridItem* const detailed = tagGridTestDetailedItem(plan.get());
    QVERIFY(detailed);
    QVERIFY2(detailed->gridError().isEmpty(), qPrintable(detailed->gridError()));
    detailed->laneSpacing()->setRawValue(10.0);
    QCOMPARE(tagGridTestSurveyDefaults(), userDefaults);
}

void TagGridTest::_newGridTerrainFollowOff()
{
    // A fresh start: the box and the built grid both without terrain following
    {
        const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan();
        TagGridItem* const item = tagGridTestItem(plan.get(), tagGridTestAnswer(true, 0.0));
        QVERIFY(item);
        QVERIFY(!tagGridTestBoxTicked(item));
        item->createGrid(tagGridTestGridParams());
        QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));
        QVERIFY(!tagGridTestBoxTicked(item));
        QVERIFY(tagGridTestBuiltRelative(item));
    }

    // After a Survey built with terrain following, whose options the Plan view remembers
    QSettings settings;
    settings.beginGroup(QString::fromLatin1(SurveyComplexItem::settingsGroup));
    const QHash<QString, QVariant> original = tagGridTestSurveyDefaults();
    const auto restoreOriginal = qScopeGuard([&settings, &original]() {
        settings.remove(QString());
        for (auto it = original.cbegin(); it != original.cend(); ++it) {
            settings.setValue(it.key(), it.value());
        }
    });
    {
        const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan();
        auto* const survey = qobject_cast<SurveyComplexItem*>(plan->missionController()->insertComplexMissionItem(
            SurveyComplexItem::canonicalName, tagGridTestOrigin, -1));
        QVERIFY(survey);
        survey->cameraCalc()->setDistanceMode(QGroundControlQmlGlobal::AltitudeFrameCalcAboveTerrain);
    }
    const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan();
    TagGridItem* const item = tagGridTestItem(plan.get(), tagGridTestAnswer(true, 0.0));
    QVERIFY(item);
    item->createGrid(tagGridTestGridParams());
    QVERIFY(!tagGridTestBoxTicked(item));
    QVERIFY(tagGridTestBuiltRelative(item));

    // Ticked, both follow; unticked, both stop
    AutoGridSurvey::Params params = tagGridTestGridParams();
    params.altitudeAmslM = 40.0;
    item->createGrid(params);
    QVERIFY(item->terrainFollowAvailable());
    item->terrainFollow()->setRawValue(true);
    QVERIFY(tagGridTestBoxTicked(item));
    QVERIFY(tagGridTestBuiltWithTerrain(item));
    item->terrainFollow()->setRawValue(false);
    QVERIFY(!tagGridTestBoxTicked(item));
    QVERIFY(tagGridTestBuiltRelative(item));
}

void TagGridTest::_heightPrefill_data()
{
    QTest::addColumn<double>("homeBearing");
    QTest::addColumn<double>("relativeAltitude");

    // Synthetic terrain rising 100 m per km to the east. Home 500 m west of the origin is about 75 m lower than the
    // ground there, 500 m east about 75 m higher.
    QTest::newRow("home low, grid high") << 270.0 << 100.0;
    QTest::newRow("home high, grid low") << 90.0 << 40.0;
}

void TagGridTest::_heightPrefill()
{
    QFETCH(double, homeBearing);
    QFETCH(double, relativeAltitude);

    const QGeoCoordinate origin = UnitTestTerrainData::linearSlopeRegion.center();
    QGeoCoordinate home = origin.atDistanceAndAzimuth(500.0, homeBearing);
    home.setAltitude(UnitTestTerrainData::heightAt(home));
    const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan(home);
    auto* const item = qobject_cast<TagGridItem*>(
        plan->missionController()->insertComplexMissionItem(TagGridItem::itemName, origin, -1));
    QVERIFY(item);

    AutoGridSurvey::Params params = tagGridTestGridParams();
    params.origin = origin;
    params.altitudeM = relativeAltitude;
    params.altitudeAmslM = home.altitude() + relativeAltitude;
    item->createGrid(params);

    // Unknown, and terrain following not offered, until QGC's terrain query answers (at once from cached tiles):
    // never the height above home
    if (!item->terrainFollowAvailable()) {
        QVERIFY(std::isnan(item->heightAboveGround()->rawValue().toDouble()));
        QCOMPARE(item->terrainStatus(), QStringLiteral("Getting terrain heights…"));
    }
    QTRY_VERIFY_WITH_TIMEOUT(item->terrainFollowAvailable(), 10000);
    QVERIFY(item->terrainStatus().isEmpty());

    // The vehicle's real height above the ground at the origin, to the metre. QGC's terrain tiles have a post every
    // arc-second (about 20 m east-west here, 2 m of this slope), so they're within 2 m of the exact slope.
    const double clearance = params.altitudeAmslM - UnitTestTerrainData::heightAt(origin);
    const double height = item->heightAboveGround()->rawValue().toDouble();
    QVERIFY2(std::abs(clearance - relativeAltitude) > 50.0, qPrintable(QString::number(clearance)));
    QVERIFY2(std::abs(height - clearance) <= 2.5, qPrintable(QStringLiteral("%1 vs %2").arg(height).arg(clearance)));
    QCOMPARE(height, std::round(height));
    QVERIFY(tagGridTestBuiltRelative(item));

    // Flown with terrain following
    item->terrainFollow()->setRawValue(true);
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));
    QVERIFY(tagGridTestBuiltWithTerrain(item));
    QCOMPARE(item->cameraCalc()->distanceToSurface()->rawValue().toDouble(), height);
    QCOMPARE(item->builder().returnItem()->altitude()->rawValue().toDouble(), height);
}

void TagGridTest::_terrainUnavailable()
{
    const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan();
    TagGridItem* const item = tagGridTestItem(plan.get(), tagGridTestAnswer(false, 0.0));
    QVERIFY(item);
    AutoGridSurvey::Params params = tagGridTestGridParams();
    params.altitudeAmslM = 530.0;
    item->createGrid(params);

    // Not downloaded, or offline: the box is greyed out, and the grid can still be flown without it
    QVERIFY(item->terrainUnavailable());
    QVERIFY(!item->terrainFollowAvailable());
    QCOMPARE(item->terrainStatus(), QStringLiteral("No terrain data for this grid (not downloaded, or offline)."));
    QVERIFY(std::isnan(item->heightAboveGround()->rawValue().toDouble()));
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));

    // A wider grid past the downloaded terrain turns terrain following off: box and grid agree
    item->setTerrainQuery(tagGridTestAnswer(true, 500.0));
    item->width()->setRawValue(140.0);
    QVERIFY(item->terrainFollowAvailable());
    QCOMPARE(item->heightAboveGround()->rawValue().toDouble(), 30.0);
    item->terrainFollow()->setRawValue(true);
    QVERIFY(tagGridTestBuiltWithTerrain(item));
    item->setTerrainQuery(tagGridTestAnswer(false, 0.0));
    item->width()->setRawValue(180.0);
    QVERIFY(!item->terrainFollowAvailable());
    QVERIFY(!tagGridTestBoxTicked(item));
    QVERIFY(tagGridTestBuiltRelative(item));
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));
}

void TagGridTest::_terrainTimeout()
{
    const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan();
    QList<TagGridTestTerrainDone> pending;
    TagGridItem* const item = tagGridTestItem(
        plan.get(),
        [&pending](const QList<QGeoCoordinate>&, TagGridTestTerrainDone done) { pending.append(std::move(done)); });
    QVERIFY(item);
    QCOMPARE(TagGridItem::TERRAIN_TIMEOUT_MS, 10000);
    item->setTerrainTimeoutMsecs(50);
    AutoGridSurvey::Params params = tagGridTestGridParams();
    params.altitudeAmslM = 530.0;
    item->createGrid(params);

    QVERIFY(item->terrainChecking());
    QCOMPARE(item->terrainStatus(), QStringLiteral("Getting terrain heights…"));
    QTRY_VERIFY_WITH_TIMEOUT(item->terrainUnavailable(), 5000);
    QVERIFY(!item->terrainChecking());
    QVERIFY(!item->terrainFollowAvailable());
    QCOMPARE(item->terrainStatus(), QStringLiteral("No terrain data for this grid (not downloaded, or offline)."));

    // The server answers late after all: terrain following is offered
    QCOMPARE(pending.count(), 1);
    pending.takeFirst()(true, tagGridTestFlatHeights({params.origin, params.origin}, 500.0));
    QVERIFY(item->terrainAvailable());
    QVERIFY(item->terrainFollowAvailable());
    QCOMPARE(item->heightAboveGround()->rawValue().toDouble(), 30.0);
    QVERIFY(item->terrainStatus().isEmpty());

    // An answer for an earlier grid changes nothing
    item->width()->setRawValue(140.0);
    QCOMPARE(pending.count(), 1);
    item->createGrid(params);
    pending.takeFirst()(false, {});
    QVERIFY(!item->terrainUnavailable());
    QVERIFY(item->terrainChecking());
}

void TagGridTest::_heightWarning()
{
    const auto restoreUnits = tagGridTestMetricUnits();
    const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan();
    TagGridItem* const item = tagGridTestItem(plan.get(), tagGridTestAnswer(true, 400.0));
    QVERIFY(item);
    AutoGridSurvey::Params params = tagGridTestGridParams();
    params.altitudeAmslM = 520.0;
    item->createGrid(params);
    QCOMPARE(item->heightAboveGround()->rawValue().toDouble(), 120.0);

    // Only with terrain following, and only above 120 m. A warning only: the grid can still be flown.
    QVERIFY(item->heightWarning().isEmpty());
    item->heightAboveGround()->setRawValue(121.0);
    QVERIFY(item->heightWarning().isEmpty());
    item->terrainFollow()->setRawValue(true);
    QCOMPARE(item->heightWarning(), QStringLiteral("Above 120 m (400 ft): check the legal ceiling."));
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));
    item->heightAboveGround()->setRawValue(200.0);
    QCOMPARE(item->builder().returnItem()->altitude()->rawValue().toDouble(), 200.0);
    tagGridTestSetUnits(true);
    QCOMPARE(item->heightWarning(), QStringLiteral("Above 394 ft (120 m): check the legal ceiling."));
    item->heightAboveGround()->setRawValue(120.0);
    QVERIFY(item->heightWarning().isEmpty());
}

UT_REGISTER_TEST(TagGridTest, TestLabel::Unit)
