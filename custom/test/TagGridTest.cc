#include "TagGridTest.h"

#include <cmath>
#include <memory>

#include <QtCore/QCoreApplication>
#include <QtCore/QEvent>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QScopeGuard>
#include <QtCore/QSettings>
#include <QtCore/QTemporaryDir>
#include <QtCore/QtMath>
#include <QtTest/QSignalSpy>
#include <QtTest/QTest>

#include "AppSettings.h"
#include "CameraCalc.h"
#include "CustomPlugin.h"
#include "CustomSettings.h"
#include "FlightPathSegment.h"
#include "MAVLinkLib.h"
#include "MissionController.h"
#include "MissionItem.h"
#include "MissionSettingsItem.h"
#include "PlanMasterController.h"
#include "QGCMAVLink.h"
#include "QGCMapPolygon.h"
#include "QmlObjectListModel.h"
#include "SettingsManager.h"
#include "SpeedSection.h"
#include "SurveyComplexItem.h"
#include "TagGridItem.h"
#include "TagGridPath.h"
#include "TagGridPlanCreator.h"
#include "TagGridTestPlan.h"
#include "TerrainProfile.h"
#include "TerrainTest.h"
#include "UnitsSettings.h"

namespace {

const QGeoCoordinate tagGridTestOrigin(47.3977, 8.5456);

/// An offline Plan-view plan with its home set, as the Plan view has before a template can be picked
std::unique_ptr<PlanMasterController> tagGridTestPlan(const QGeoCoordinate& home = tagGridTestOrigin)
{
    return tagGridOfflinePlan(home);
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
    TagGridItem* const item = tagGridInsertItem(plan, tagGridTestOrigin);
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

/// The grid's altitudes are relative, or calculated above terrain
bool tagGridTestBuiltWithTerrain(TagGridItem* item)
{
    return item->cameraCalc()->distanceMode() == QGroundControlQmlGlobal::AltitudeFrameCalcAboveTerrain;
}

bool tagGridTestBuiltRelative(TagGridItem* item)
{
    return item->cameraCalc()->distanceMode() == QGroundControlQmlGlobal::AltitudeFrameRelative;
}

/// A plan with its home on the flat 10 m unit-test terrain, at that AMSL altitude. QGC's own terrain lookup for the
/// home gives the same 10 m when it answers.
std::unique_ptr<PlanMasterController> tagGridTestFlatPlan()
{
    std::unique_ptr<PlanMasterController> plan = tagGridTestPlan(UnitTestTerrainData::flat10Region.center());
    MissionSettingsItem* const home = plan->missionController()->visualItems()->value<MissionSettingsItem*>(0);
    home->plannedHomePositionAltitude()->setRawValue(UnitTestTerrainData::Flat10Region::amslElevation);
    return plan;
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

TagGridPath::Params tagGridTestGridParams()
{
    TagGridPath::Params params;  // the settings' defaults: lanes along, 100 × 100 m, 20 m lanes
    params.origin = tagGridTestOrigin;
    params.headingDeg = 37.5;
    params.altitudeM = 30.0;
    return params;
}

/// On the flat 10 m unit-test terrain, 30 m above home: the grid flies at 40 m AMSL without terrain following. The
/// vehicle hovers 0.4 m higher, as GPS and barometer rarely agree.
TagGridPath::Params tagGridTestFlatParams(bool along)
{
    TagGridPath::Params params = tagGridTestGridParams();
    params.origin = UnitTestTerrainData::flat10Region.center();
    params.laneDirection = along ? TagGridPath::LaneDirection::Along : TagGridPath::LaneDirection::Across;
    params.altitudeAmslM = 40.4;
    return params;
}

TagGridItem* tagGridTestDetailedItem(PlanMasterController* plan)
{
    TagGridItem* const item = tagGridInsertItem(plan, tagGridTestOrigin);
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

    TagGridPath::Params params;
    params.laneDirection = along ? TagGridPath::LaneDirection::Along : TagGridPath::LaneDirection::Across;
    params.widthM = width;
    params.depthM = depth;
    params.spacingM = spacing;
    TagGridPath::snapLaneSpan(params, {.widthMin = 10.0, .widthMax = 500.0, .depthMin = 10.0, .depthMax = 500.0});

    QCOMPARE(params.widthM, expectedWidth);
    QCOMPARE(params.depthM, expectedDepth);
}

void TagGridTest::_gridFollowsEdits()
{
    const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan();
    QmlObjectListModel* const visualItems = plan->missionController()->visualItems();
    TagGridItem* const item = tagGridTestDetailedItem(plan.get());
    QVERIFY(item);

    // Lanes along the heading: the origin, six lanes of four waypoints, the waypoint back at the origin
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));
    QCOMPARE(item->laneCount(), 6);
    QCOMPARE(item->flightPath().count(), 1 + 6 * 4 + 1);
    QCOMPARE(item->flightPath().first(), tagGridTestOrigin);
    QCOMPARE(item->flightPath().last(), tagGridTestOrigin);
    QCOMPARE(plan->missionController()->readyForSaveState(), int(VisualMissionItem::ReadyForSave));

    // Across it: a lead-in before the lanes and a lead-out after them
    item->laneDirection()->setRawValue(CustomSettings::GridLanesAcross);
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));
    QCOMPARE(item->flightPath().count(), 1 + 1 + 6 * 4 + 1 + 1);

    // Back along it, a width which isn't whole lanes snaps to an even lane count
    item->laneDirection()->setRawValue(CustomSettings::GridLanesAlong);
    item->width()->setRawValue(50.0);
    QCOMPARE(item->width()->rawValue().toDouble(), 60.0);
    QCOMPARE(item->laneCount(), 4);
    QCOMPARE(item->visualTransectPoints().count(), item->flightPath().count() - 1);

    // Whatever its values, the grid is the plan's one item after home: none of its waypoints can be edited or deleted
    // on its own
    QCOMPARE(visualItems->count(), 2);
    QCOMPARE(visualItems->get(1), item);
}

void TagGridTest::_invalidGridCantBeUploaded()
{
    const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan();
    MissionController* const missionController = plan->missionController();
    TagGridItem* const item = tagGridTestDetailedItem(plan.get());
    QVERIFY(item);
    QCOMPARE(missionController->readyForSaveState(), int(VisualMissionItem::ReadyForSave));

    // Faster than the vehicle's maximum speed
    TagGridPath::Params params = tagGridTestGridParams();
    params.maxSpeedMS = 5.0;
    item->createGrid(params);

    QVERIFY(!item->gridError().isEmpty());
    QVERIFY(!item->surveyAreaPolygon()->isValid());
    QVERIFY(item->flightPath().isEmpty());
    QVERIFY(item->visualTransectPoints().isEmpty());
    QCOMPARE(missionController->readyForSaveState(), int(VisualMissionItem::NotReadyForSaveData));

    item->cruiseSpeed()->setRawValue(4.0);
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));
    QVERIFY(!item->flightPath().isEmpty());
    QCOMPARE(missionController->readyForSaveState(), int(VisualMissionItem::ReadyForSave));

    // A grid over the 20 minute limit
    item->laneDirection()->setRawValue(CustomSettings::GridLanesAcross);
    item->depth()->setRawValue(500.0);
    item->laneSpacing()->setRawValue(4.0);
    QVERIFY2(item->gridError().startsWith(QStringLiteral("Grid would take about")), qPrintable(item->gridError()));
    QVERIFY(item->estimatedTimeS() > TagGridPath::MAX_GRID_TIME_S);
    QCOMPARE(missionController->readyForSaveState(), int(VisualMissionItem::NotReadyForSaveData));
}

void TagGridTest::_missionOffsetMovesWholeGrid()
{
    const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan();
    QList<QList<QGeoCoordinate>> queriedPaths;
    TagGridItem* const item =
        tagGridTestItem(plan.get(), [&queriedPaths](const QList<QGeoCoordinate>& path, TagGridTestTerrainDone done) {
            queriedPaths.append(path);
            done(true, tagGridTestFlatHeights(path, 0.0));
        });
    QVERIFY(item);
    TagGridPath::Params params = tagGridTestGridParams();
    params.laneDirection = TagGridPath::LaneDirection::Across;
    params.altitudeAmslM = 145.0;
    params.terrainFollow = true;
    params.heightAboveGroundM = 30.0;
    item->createGrid(params);
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));
    const QList<QGeoCoordinate> before = item->flightPath();
    QVERIFY(!before.isEmpty());
    const qsizetype queriesBefore = queriedPaths.count();

    // East and up in one go: neither may undo the other
    plan->missionController()->offsetMission(25.0, 0.0, 10.0, true, true);

    QCOMPARE(item->heightAboveGround()->rawValue().toDouble(), 40.0);
    QCOMPARE(item->cameraCalc()->distanceToSurface()->rawValue().toDouble(), 40.0);
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));

    // Every lane, the lead-in and lead-out and the return waypoint move together. The path still starts where the
    // vehicle is: the leg out to the moved grid is the one flown, for the clearance and the time estimate.
    const QList<QGeoCoordinate> after = item->flightPath();
    QCOMPARE(after.count(), before.count());
    QCOMPARE(after.first(), before.first());
    for (qsizetype i = 1; i < before.count(); i++) {
        QVERIFY2(std::abs(before[i].distanceTo(after[i]) - 25.0) < 0.1,
                 qPrintable(QString::number(before[i].distanceTo(after[i]))));
        QVERIFY2(std::abs(before[i].azimuthTo(after[i]) - 90.0) < 0.5,
                 qPrintable(QString::number(before[i].azimuthTo(after[i]))));
    }
    const QVariantList transectPoints = item->visualTransectPoints();
    QCOMPARE(transectPoints.count(), after.count() - 1);
    for (qsizetype i = 0; i < transectPoints.count(); i++) {
        QCOMPARE(transectPoints[i].value<QGeoCoordinate>(), after[i + 1]);
    }

    QmlObjectListModel* const segments = item->flightPathSegments();
    QTRY_VERIFY_WITH_TIMEOUT(segments->count() > 0, TestTimeout::mediumMs());
    QTRY_VERIFY_WITH_TIMEOUT(segments->value<FlightPathSegment*>(0)->coordinate1().distanceTo(after.first()) < 0.01,
                             TestTimeout::mediumMs());
    QVERIFY(segments->value<FlightPathSegment*>(0)->coordinate2().distanceTo(after[1]) < 0.01);
    QCOMPARE(segments->value<FlightPathSegment*>(0)->coord1AMSLAlt(), params.altitudeAmslM);
    QTRY_COMPARE_WITH_TIMEOUT(item->readyForSaveState(), VisualMissionItem::ReadyForSave, TestTimeout::mediumMs());
    QTRY_COMPARE_WITH_TIMEOUT(segments->value<FlightPathSegment*>(0)->coord2AMSLAlt(), item->amslEntryAlt(),
                              TestTimeout::mediumMs());
    const QVariantList outbound = item->outboundPath();
    QCOMPARE(outbound.count(), 2);
    QVERIFY(outbound.first().value<QGeoCoordinate>().distanceTo(after.first()) < 0.01);
    QVERIFY(outbound.last().value<QGeoCoordinate>().distanceTo(after[1]) < 0.01);
    QVERIFY(std::abs(item->profileEntryDistance() - after.first().distanceTo(after[1])) < 0.01);
    double pathDistance = 0.0;
    for (qsizetype i = 1; i < after.count(); ++i) {
        pathDistance += after[i - 1].distanceTo(after[i]);
    }
    QVERIFY(std::abs(item->complexDistance() - pathDistance) < 0.01);
    TerrainProfile profile;
    profile.setVisibleWidth(500.0);
    profile.setMissionController(plan->missionController());
    QTRY_VERIFY_WITH_TIMEOUT(profile.property("maxAMSLAlt").toDouble() >= params.altitudeAmslM,
                             TestTimeout::mediumMs());
    QObject missionItemParent;
    QList<MissionItem*> missionItems;
    item->appendMissionItems(missionItems, &missionItemParent);
    QCOMPARE(missionItems.count(), item->waypointCount());
    QVERIFY(missionItems.first()->coordinate().distanceTo(after[1]) < 0.01);

    // The clearance and the estimate are for the path where it now is
    QVERIFY(queriedPaths.count() > queriesBefore);
    QCOMPARE(queriedPaths.last(), after);

    MissionController* const controller = plan->missionController();
    QVERIFY(controller->insertSimpleMissionItem(after.first().atDistanceAndAzimuth(50.0, 0.0), 1));
    QTRY_VERIFY_WITH_TIMEOUT(item->outboundPath().isEmpty(), TestTimeout::mediumMs());
    QTRY_VERIFY_WITH_TIMEOUT(segments->value<FlightPathSegment*>(0)->coordinate1().distanceTo(after[1]) < 0.01,
                             TestTimeout::mediumMs());
    QCOMPARE(item->profileEntryDistance(), 0.0);
    controller->removeVisualItem(1);
    QTRY_COMPARE_WITH_TIMEOUT(item->outboundPath().count(), 2, TestTimeout::mediumMs());
    QTRY_VERIFY_WITH_TIMEOUT(segments->value<FlightPathSegment*>(0)->coordinate1().distanceTo(after.first()) < 0.01,
                             TestTimeout::mediumMs());
}

void TagGridTest::_altitudeOffsetOnInvalidGrid()
{
    const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan();
    TagGridItem* const item = tagGridTestItem(plan.get(), tagGridTestAnswer(true, 0.0));
    QVERIFY(item);
    TagGridPath::Params params = tagGridTestGridParams();
    params.altitudeM = 55.0;
    params.terrainFollow = true;
    params.heightAboveGroundM = 30.0;
    item->createGrid(params);
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));

    // Terrain following is turned off while the grid can't be laid out: it flies at its relative altitude again
    item->cruiseSpeed()->setRawValue(0.0);
    QVERIFY(!item->gridError().isEmpty());
    item->terrainFollow()->setRawValue(false);

    // An altitude offset then raises that relative altitude, not the height above ground flown before
    plan->missionController()->offsetMission(0.0, 0.0, 10.0, true, true);
    QCOMPARE(item->params().altitudeM, 65.0);
    item->cruiseSpeed()->setRawValue(6.0);
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));
    QCOMPARE(item->cameraCalc()->distanceToSurface()->rawValue().toDouble(), 65.0);
    QVERIFY(tagGridTestBuiltRelative(item));
}

void TagGridTest::_staleGridLeavesReplacementPlanAlone()
{
    const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan();
    QList<TagGridTestTerrainDone> pending;
    TagGridItem* const item = tagGridTestItem(
        plan.get(),
        [&pending](const QList<QGeoCoordinate>&, TagGridTestTerrainDone done) { pending.append(std::move(done)); });
    QVERIFY(item);
    TagGridPath::Params params = tagGridTestGridParams();
    params.terrainFollow = true;
    params.heightAboveGroundM = 30.0;
    item->createGrid(params);
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));
    QCOMPARE(pending.count(), 1);

    // The plan is replaced while the old grid still waits for its terrain answer. QGC keeps the discarded
    // items alive briefly for the view, so the old grid can still react to the answer.
    MissionController* const missionController = plan->missionController();
    missionController->removeAll();
    QCOMPARE(missionController->visualItems()->count(), 1);

    // The answer unticks terrain following on the old grid, which lays it out again, but the replacement plan
    // must stay untouched
    pending.takeFirst()(false, {});
    QCOMPARE(missionController->visualItems()->count(), 1);
    MissionSettingsItem* const settingsItem = missionController->visualItems()->value<MissionSettingsItem*>(0);
    QVERIFY(settingsItem);
    QVERIFY(!settingsItem->speedSection()->specifyFlightSpeed());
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
    TagGridPath::Params params = tagGridTestGridParams();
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
    TagGridItem* const item = tagGridInsertItem(plan.get(), origin);
    QVERIFY(item);

    TagGridPath::Params params = tagGridTestGridParams();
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
}

void TagGridTest::_terrainUnavailable()
{
    const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan();
    TagGridItem* const item = tagGridTestItem(plan.get(), tagGridTestAnswer(false, 0.0));
    QVERIFY(item);
    TagGridPath::Params params = tagGridTestGridParams();
    params.altitudeAmslM = 530.0;
    item->createGrid(params);

    // Not downloaded, or offline: the box is greyed out, and the grid can still be flown without it
    QVERIFY(item->terrainUnavailable());
    QVERIFY(!item->terrainFollowAvailable());
    QCOMPARE(item->terrainStatus(), QStringLiteral("No terrain data for this grid (not downloaded, or offline)."));
    QVERIFY(std::isnan(item->heightAboveGround()->rawValue().toDouble()));
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));

    // A wider grid past the downloaded terrain must keep terrain following selected
    item->setTerrainQuery(tagGridTestAnswer(true, 500.0));
    item->width()->setRawValue(140.0);
    QVERIFY(item->terrainFollowAvailable());
    QCOMPARE(item->heightAboveGround()->rawValue().toDouble(), 30.0);
    item->terrainFollow()->setRawValue(true);
    QVERIFY(tagGridTestBuiltWithTerrain(item));
    QTRY_COMPARE_WITH_TIMEOUT(plan->missionController()->readyForSaveState(), int(VisualMissionItem::ReadyForSave),
                              TestTimeout::mediumMs());
    TagGridTestTerrainDone answer;
    item->setTerrainQuery(
        [&answer](const QList<QGeoCoordinate>&, TagGridTestTerrainDone done) { answer = std::move(done); });
    item->width()->setRawValue(180.0);
    QVERIFY(!item->terrainFollowAvailable());
    QVERIFY(tagGridTestBoxTicked(item));
    QVERIFY(tagGridTestBuiltWithTerrain(item));
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));
    QTRY_COMPARE_WITH_TIMEOUT(item->TransectStyleComplexItem::readyForSaveState(), VisualMissionItem::ReadyForSave,
                              TestTimeout::mediumMs());
    QCOMPARE(plan->missionController()->readyForSaveState(), int(VisualMissionItem::NotReadyForSaveTerrain));
    QVERIFY(answer);
    answer(false, {});
    QVERIFY(tagGridTestBoxTicked(item));
    QCOMPARE(plan->missionController()->readyForSaveState(), int(VisualMissionItem::NotReadyForSaveTerrain));
    QVERIFY(item->terrainUnavailableText().isEmpty());

    item->setTerrainQuery(tagGridTestAnswer(true, 500.0));
    item->width()->setRawValue(140.0);
    QVERIFY(tagGridTestBoxTicked(item));
    QVERIFY(tagGridTestBuiltWithTerrain(item));
    QCOMPARE(item->heightAboveGround()->rawValue().toDouble(), 30.0);
    QTRY_COMPARE_WITH_TIMEOUT(plan->missionController()->readyForSaveState(), int(VisualMissionItem::ReadyForSave),
                              TestTimeout::mediumMs());

    item->setTerrainQuery(tagGridTestAnswer(false, 0.0));
    item->width()->setRawValue(180.0);
    QVERIFY(tagGridTestBoxTicked(item));
    item->terrainFollow()->setRawValue(false);
    QVERIFY(!tagGridTestBoxTicked(item));
    QVERIFY(tagGridTestBuiltRelative(item));
    QCOMPARE(plan->missionController()->readyForSaveState(), int(VisualMissionItem::ReadyForSave));
}

void TagGridTest::_terrainTimeout()
{
    const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan();
    QList<TagGridTestTerrainDone> pending;
    TagGridItem* const item = tagGridTestItem(
        plan.get(),
        [&pending](const QList<QGeoCoordinate>&, TagGridTestTerrainDone done) { pending.append(std::move(done)); });
    QVERIFY(item);
    item->setTerrainTimeoutMsecs(50);
    TagGridPath::Params params = tagGridTestGridParams();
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

    item->terrainFollow()->setRawValue(true);
    QCOMPARE(pending.count(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(item->terrainUnavailable(), TestTimeout::mediumMs());
    QVERIFY(tagGridTestBoxTicked(item));
    QVERIFY(tagGridTestBuiltWithTerrain(item));
    QCOMPARE(plan->missionController()->readyForSaveState(), int(VisualMissionItem::NotReadyForSaveTerrain));
    pending.takeFirst()(true, tagGridTestFlatHeights(item->flightPath(), 500.0));
    QVERIFY(tagGridTestBoxTicked(item));
    QTRY_COMPARE_WITH_TIMEOUT(plan->missionController()->readyForSaveState(), int(VisualMissionItem::ReadyForSave),
                              TestTimeout::mediumMs());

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
    TagGridPath::Params params = tagGridTestGridParams();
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
    QCOMPARE(item->cameraCalc()->distanceToSurface()->rawValue().toDouble(), 200.0);
    tagGridTestSetUnits(true);
    QCOMPARE(item->heightWarning(), QStringLiteral("Above 394 ft (120 m): check the legal ceiling."));
    SettingsManager::instance()->unitsSettings()->horizontalDistanceUnits()->setRawValue(
        UnitsSettings::HorizontalDistanceUnitsMeters);
    QCOMPARE(item->heightAboveGround()->cookedUnits(), QStringLiteral("ft"));
    item->heightAboveGround()->setRawValue(120.0);
    QVERIFY(item->heightWarning().isEmpty());
}

void TagGridTest::_creatorSupportsMultirotorsOnly()
{
    const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan();
    TagGridPlanCreator creator(plan.get(), nullptr);

    QVERIFY(creator.supportsVehicleClass(QGCMAVLink::VehicleClassMultiRotor));
    QVERIFY(!creator.supportsVehicleClass(QGCMAVLink::VehicleClassFixedWing));
    QVERIFY(!creator.supportsVehicleClass(QGCMAVLink::VehicleClassVTOL));
}

void TagGridTest::_lowestClearanceMaths()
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
    const TagGridItem::SegmentHeights heights{{90.0, 125.0, 90.0}, {90.0, 90.0, 130.0, 90.0}};
    QVERIFY(std::abs(TagGridItem::lowestClearanceM(path, heights, planned) - (-5.0)) < 0.01);
    const TagGridItem::SegmentHeights lower{{90.0, 100.0, 90.0}, {90.0, 90.0, 130.0, 90.0}};
    QVERIFY(std::abs(TagGridItem::lowestClearanceM(path, lower, planned) - 10.0) < 0.01);

    // Anything missing: unknown
    QVERIFY(std::isnan(TagGridItem::lowestClearanceM(path, {{90.0, 90.0}}, planned)));
    QVERIFY(std::isnan(TagGridItem::lowestClearanceM(path, heights, {})));
    // The vehicle starts 5 m above the terrain at a: the leg out counts only where it is lower than that
    const TagGridItem::SegmentHeights startLow{{95.0, 100.0, 90.0}, {90.0, 90.0, 90.0, 90.0}};
    QVERIFY(std::abs(TagGridItem::lowestClearanceM(path, startLow, planned) - 50.0) < 0.01);
    const TagGridItem::SegmentHeights ridge{{95.0, 118.0, 90.0}, {90.0, 90.0, 90.0, 90.0}};
    QVERIFY(std::abs(TagGridItem::lowestClearanceM(path, ridge, planned) - 2.0) < 0.01);
    // No terrain heights for the leg out: the rest of the path still counts
    const TagGridItem::SegmentHeights noOrigin{{}, {90.0, 90.0, 90.0, 90.0}};
    QVERIFY(std::abs(TagGridItem::lowestClearanceM(path, noOrigin, planned) - 50.0) < 0.01);

    QList<QGeoCoordinate> noAltitude = planned;
    noAltitude[1].setAltitude(qQNaN());
    QVERIFY(std::isnan(TagGridItem::lowestClearanceM(path, heights, noAltitude)));
}

void TagGridTest::_clearance_data()
{
    QTest::addColumn<bool>("along");
    QTest::addColumn<double>("terrainAmsl");
    QTest::addColumn<QString>("text");

    const QString low = QStringLiteral(". Low clearance over terrain: check the path");
    // The grid flies at 40 m AMSL: home 10 m + 30 m
    QTest::newRow("along 20 m") << true << 20.0 << QStringLiteral("Lowest clearance 20 m");
    QTest::newRow("along 19.9 m") << true << 20.1 << (QStringLiteral("Lowest clearance 19 m") + low);
    QTest::newRow("along 35 m") << true << 5.0 << QStringLiteral("Lowest clearance 35 m");
    QTest::newRow("along -5 m") << true << 45.0 << (QStringLiteral("Lowest clearance -5 m") + low);
    QTest::newRow("across 20 m") << false << 20.0 << QStringLiteral("Lowest clearance 20 m");
    QTest::newRow("across 19.9 m") << false << 20.1 << (QStringLiteral("Lowest clearance 19 m") + low);
}

void TagGridTest::_clearance()
{
    QFETCH(bool, along);
    QFETCH(double, terrainAmsl);
    QFETCH(QString, text);

    const auto restoreUnits = tagGridTestMetricUnits();
    const std::unique_ptr<PlanMasterController> plan = tagGridTestFlatPlan();
    QVERIFY(plan);
    TagGridItem* const item = tagGridTestItem(plan.get(), tagGridTestAnswer(true, terrainAmsl));
    QVERIFY(item);
    item->createGrid(tagGridTestFlatParams(along));

    QVERIFY(item->terrainAvailable());
    QVERIFY(item->terrainUnavailableText().isEmpty());
    QVERIFY2(std::abs(item->lowestClearance() - (40.0 - terrainAmsl)) < 1e-6,
             qPrintable(QString::number(item->lowestClearance())));
    QCOMPARE(item->clearanceLow(), (40.0 - terrainAmsl) < 20.0);
    QCOMPARE(item->clearanceText(), text);
    QCOMPARE(TagGridItem::MIN_TERRAIN_CLEARANCE_M, 20.0);

    // A warning only: the plan can still be uploaded
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));
    QCOMPARE(plan->missionController()->readyForSaveState(), int(VisualMissionItem::ReadyForSave));

    // In the app's vertical unit, rounded down: 20 m = 65.6 ft
    if (terrainAmsl == 20.0) {
        tagGridTestSetUnits(true);
        QCOMPARE(item->clearanceText(), QStringLiteral("Lowest clearance 65 ft"));
    }
}

void TagGridTest::_clearanceIncludesLegsOutAndBack()
{
    // Terrain 0 m everywhere except a 30 m ridge in the middle of one segment of the path: the leg out from the origin
    // (the first segment) or the leg back to it (the last). The grid flies at 40 m AMSL.
    for (const bool along : {true, false}) {
        for (const bool legOut : {true, false}) {
            const std::unique_ptr<PlanMasterController> plan = tagGridTestFlatPlan();
            QVERIFY(plan);
            TagGridItem* const item =
                tagGridTestItem(plan.get(), [legOut](const QList<QGeoCoordinate>& path, TagGridTestTerrainDone done) {
                    TagGridItem::SegmentHeights heights = tagGridTestFlatHeights(path, 0.0);
                    heights[legOut ? 0 : heights.count() - 1][1] = 30.0;
                    done(true, heights);
                });
            QVERIFY(item);
            item->createGrid(tagGridTestFlatParams(along));
            QVERIFY2(
                std::abs(item->lowestClearance() - 10.0) < 0.21,
                qPrintable(
                    QStringLiteral("along %1 leg out %2: %3").arg(along).arg(legOut).arg(item->lowestClearance())));
            QVERIFY(item->clearanceLow());
            QVERIFY(item->gridError().isEmpty());
        }
    }
}

void TagGridTest::_clearanceLegOut()
{
    // Flat terrain at 10 m AMSL; the grid flies at 40 m AMSL, 30 m above it. The vehicle hovers 15 m above the
    // terrain when the grid is made: its own height is not flagged, the grid's is shown.
    const auto restoreUnits = tagGridTestMetricUnits();
    for (const bool along : {true, false}) {
        TagGridPath::Params params = tagGridTestFlatParams(along);
        params.altitudeAmslM = 25.0;

        const std::unique_ptr<PlanMasterController> plan = tagGridTestFlatPlan();
        QVERIFY(plan);
        TagGridItem* const item = tagGridTestItem(plan.get(), tagGridTestAnswer(true, 10.0));
        QVERIFY(item);
        item->createGrid(params);
        QVERIFY2(std::abs(item->lowestClearance() - 30.0) < 1e-6, qPrintable(QString::number(item->lowestClearance())));
        QCOMPARE(item->clearanceText(), QStringLiteral("Lowest clearance 30 m"));
        QVERIFY(!item->clearanceLow());

        // A 20 m ridge halfway along the leg out, where the drone climbing from 25 m to 40 m AMSL is at 32.5 m: 12.5 m
        // above the ridge, lower than the 15 m it started with, so it still counts
        const std::unique_ptr<PlanMasterController> ridgePlan = tagGridTestFlatPlan();
        QVERIFY(ridgePlan);
        TagGridItem* const ridgeItem =
            tagGridTestItem(ridgePlan.get(), [](const QList<QGeoCoordinate>& path, TagGridTestTerrainDone done) {
                TagGridItem::SegmentHeights heights = tagGridTestFlatHeights(path, 10.0);
                heights[0][1] = 20.0;
                done(true, heights);
            });
        QVERIFY(ridgeItem);
        ridgeItem->createGrid(params);
        QVERIFY2(std::abs(ridgeItem->lowestClearance() - 12.5) < 0.01,
                 qPrintable(QStringLiteral("along %1: %2").arg(along).arg(ridgeItem->lowestClearance())));
        QVERIFY(ridgeItem->clearanceLow());
    }
}

void TagGridTest::_clearanceVehicleBelowTerrain()
{
    // As in SITL, where Gazebo's ground is flat: the vehicle 2 m "below" the flat 10 m terrain, and a grid flown
    // 10 m above the terrain. The line gives the grid's own lowest clearance, not the vehicle's -2 m.
    const auto restoreUnits = tagGridTestMetricUnits();
    const std::unique_ptr<PlanMasterController> plan = tagGridTestFlatPlan();
    QVERIFY(plan);
    TagGridItem* const item = tagGridInsertItem(plan.get(), UnitTestTerrainData::flat10Region.center());
    QVERIFY(item);
    TagGridPath::Params params = tagGridTestFlatParams(true);
    params.altitudeAmslM = 8.0;
    item->createGrid(params);
    QTRY_VERIFY_WITH_TIMEOUT(std::isfinite(item->lowestClearance()), 10000);
    QVERIFY2(std::abs(item->lowestClearance() - 30.0) < 0.01, qPrintable(QString::number(item->lowestClearance())));

    item->terrainFollow()->setRawValue(true);
    item->heightAboveGround()->setRawValue(10.0);
    QTRY_VERIFY_WITH_TIMEOUT(std::isfinite(item->lowestClearance()), 10000);
    QVERIFY2(std::abs(item->lowestClearance() - 10.0) < 0.01, qPrintable(QString::number(item->lowestClearance())));
    QCOMPARE(item->clearanceText(),
             QStringLiteral("Lowest clearance 10 m. Low clearance over terrain: check the path"));
}

void TagGridTest::_clearanceWithQgcTerrain()
{
    // QGC's own terrain query, answered by the flat 10 m unit-test terrain
    const auto restoreUnits = tagGridTestMetricUnits();
    const std::unique_ptr<PlanMasterController> plan = tagGridTestFlatPlan();
    QVERIFY(plan);
    TagGridItem* const item = tagGridInsertItem(plan.get(), UnitTestTerrainData::flat10Region.center());
    QVERIFY(item);
    TagGridPath::Params params = tagGridTestFlatParams(true);
    params.altitudeAmslM = 60.4;
    item->createGrid(params);
    QTRY_VERIFY_WITH_TIMEOUT(std::isfinite(item->lowestClearance()), 10000);

    // Terrain following off: the grid at home's 10 m + 30 m, 30 m above the terrain. The vehicle starts higher.
    QVERIFY2(std::abs(item->lowestClearance() - 30.0) < 0.01, qPrintable(QString::number(item->lowestClearance())));
    QCOMPARE(item->clearanceText(), QStringLiteral("Lowest clearance 30 m"));

    // On, at the vehicle's own 50 m above the terrain: the terrain-calculated altitudes, once QGC has them
    QCOMPARE(item->heightAboveGround()->rawValue().toDouble(), 50.0);
    item->terrainFollow()->setRawValue(true);
    QTRY_VERIFY_WITH_TIMEOUT(std::isfinite(item->lowestClearance()), 10000);
    QVERIFY2(std::abs(item->lowestClearance() - 50.0) < 0.01, qPrintable(QString::number(item->lowestClearance())));
    QCOMPARE(item->clearanceText(), QStringLiteral("Lowest clearance 50 m"));
    QVERIFY(!item->clearanceLow());
}

void TagGridTest::_terrainUnavailableWarning()
{
    const auto restoreUnits = tagGridTestMetricUnits();

    // No terrain data: the warning gives the grid's planned AMSL altitude, and the plan can still be uploaded
    for (const bool along : {true, false}) {
        const std::unique_ptr<PlanMasterController> plan = tagGridTestFlatPlan();
        QVERIFY(plan);
        TagGridItem* const item = tagGridTestItem(plan.get(), tagGridTestAnswer(false, 0.0));
        QVERIFY(item);
        item->createGrid(tagGridTestFlatParams(along));
        QVERIFY(item->clearanceText().isEmpty());
        QCOMPARE(
            item->terrainUnavailableText(),
            QStringLiteral("Terrain data unavailable. Make sure the whole flight path clears terrain at 40 m MSL."));
        QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));
        QCOMPARE(plan->missionController()->readyForSaveState(), int(VisualMissionItem::ReadyForSave));
    }
    const std::unique_ptr<PlanMasterController> plan = tagGridTestFlatPlan();
    QVERIFY(plan);
    TagGridItem* const item = tagGridTestItem(plan.get(), tagGridTestAnswer(false, 0.0));
    QVERIFY(item);
    item->createGrid(tagGridTestFlatParams(true));

    QSignalSpy terrainChangedSpy(item, &TagGridItem::terrainChanged);
    QVERIFY(terrainChangedSpy.isValid());
    MissionSettingsItem* const home = plan->missionController()->visualItems()->value<MissionSettingsItem*>(0);
    QVERIFY(home);
    home->plannedHomePositionAltitude()->setRawValue(20.0);
    QVERIFY(terrainChangedSpy.count() > 0);
    QCOMPARE(item->terrainUnavailableText(),
             QStringLiteral("Terrain data unavailable. Make sure the whole flight path clears terrain at 50 m MSL."));

    tagGridTestSetUnits(true);
    QCOMPARE(item->terrainUnavailableText(),
             QStringLiteral("Terrain data unavailable. Make sure the whole flight path clears terrain at 164 ft MSL."));
    tagGridTestSetUnits(false);

    // No answer within the terrain timeout counts as no data
    const std::unique_ptr<PlanMasterController> timedPlan = tagGridTestFlatPlan();
    QVERIFY(timedPlan);
    TagGridItem* const timed =
        tagGridTestItem(timedPlan.get(), [](const QList<QGeoCoordinate>&, TagGridTestTerrainDone) {});
    QVERIFY(timed);
    timed->setTerrainTimeoutMsecs(50);
    timed->createGrid(tagGridTestFlatParams(true));
    QVERIFY(timed->terrainUnavailableText().isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(timed->terrainUnavailable(), 5000);
    QCOMPARE(timed->terrainUnavailableText(),
             QStringLiteral("Terrain data unavailable. Make sure the whole flight path clears terrain at 40 m MSL."));
    QVERIFY(timed->clearanceText().isEmpty());
    QVERIFY(timed->gridError().isEmpty());
}

void TagGridTest::_summary()
{
    const auto restoreUnits = tagGridTestMetricUnits();
    const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan();
    TagGridItem* const item = tagGridTestItem(plan.get(), tagGridTestAnswer(true, 0.0));
    QVERIFY(item);
    TagGridPath::Params params = tagGridTestGridParams();
    params.altitudeAmslM = 38.4;
    item->createGrid(params);

    const QString minutes = QString::number(item->estimatedMinutes(), 'f', 1);
    QCOMPARE(item->summary(), QStringLiteral("6 lanes, about %1 min, alt 30 m").arg(minutes));

    Fact* const defaultAltitude = SettingsManager::instance()->appSettings()->defaultMissionItemAltitude();
    const QVariant savedDefaultAltitude = defaultAltitude->rawValue();
    const auto restoreDefaultAltitude =
        qScopeGuard([defaultAltitude, savedDefaultAltitude] { defaultAltitude->setRawValue(savedDefaultAltitude); });
    defaultAltitude->setRawValue(45.0);
    plan->missionController()->applyDefaultMissionAltitude();
    QVERIFY_TRUE_WAIT(item->summary().endsWith(QStringLiteral("alt 45 m")), TestTimeout::shortMs());

    item->width()->setRawValue(item->width()->rawValue().toDouble() + 10.0);
    QVERIFY(item->summary().endsWith(QStringLiteral("alt 45 m")));
    QCOMPARE(item->cameraCalc()->distanceToSurface()->rawValue().toDouble(), 45.0);

    defaultAltitude->setRawValue(5.0);
    plan->missionController()->applyDefaultMissionAltitude();
    QTRY_VERIFY(!item->gridError().isEmpty());
    QVERIFY(item->gridError().startsWith(QStringLiteral("Altitude must be at least")));
    QCOMPARE(plan->missionController()->readyForSaveState(), int(VisualMissionItem::NotReadyForSaveData));

    defaultAltitude->setRawValue(45.0);
    plan->missionController()->applyDefaultMissionAltitude();
    QVERIFY_TRUE_WAIT(item->gridError().isEmpty(), TestTimeout::shortMs());

    item->terrainFollow()->setRawValue(true);
    QVERIFY(item->summary().endsWith(QStringLiteral("38 m above terrain")));

    // In the app's vertical unit
    QSignalSpy gridChangedSpy(item, &TagGridItem::gridChanged);
    tagGridTestSetUnits(true);
    QVERIFY(gridChangedSpy.count() > 0);
    QVERIFY(item->summary().endsWith(QStringLiteral("125 ft above terrain")));
    item->terrainFollow()->setRawValue(false);
    QVERIFY(item->summary().endsWith(QStringLiteral("alt 148 ft")));

    // A grid which can't be flown has no summary
    item->cruiseSpeed()->setRawValue(0.0);
    QVERIFY(item->summary().isEmpty());
}

void TagGridTest::_timeEstimate_data()
{
    QTest::addColumn<bool>("along");
    QTest::addColumn<double>("flownS");

    // Flown in SITL: sitl_runs/2026-12-07_normal_2 and _3, mission_time_s
    QTest::newRow("along") << true << 201.3;
    QTest::newRow("across") << false << 215.7;
}

void TagGridTest::_timeEstimate()
{
    QFETCH(bool, along);
    QFETCH(double, flownS);

    const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan();
    TagGridItem* const item = tagGridTestItem(plan.get(), tagGridTestAnswer(true, 0.0));
    QVERIFY(item);
    TagGridPath::Params params = tagGridTestGridParams();
    params.laneDirection = along ? TagGridPath::LaneDirection::Along : TagGridPath::LaneDirection::Across;
    item->createGrid(params);
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));

    const double estimateS = item->estimatedTimeS();
    const double waypointsS = item->waypointCount() * TagGridPath::TIME_PER_WAYPOINT_S;
    QCOMPARE(item->waypointCount(), along ? 25 : 27);
    QCOMPARE(estimateS, TagGridPath::estimatedTimeS(item->flightPath(), params.cruiseSpeedMS, item->waypointCount()));
    QVERIFY2(std::abs(estimateS - flownS) <= 0.1 * flownS,
             qPrintable(QStringLiteral("estimate %1 s (path %2 s + waypoints %3 s), flown %4 s")
                            .arg(estimateS)
                            .arg(estimateS - waypointsS)
                            .arg(waypointsS)
                            .arg(flownS)));
    QCOMPARE(item->estimatedMinutes(), estimateS / 60.0);
}

void TagGridTest::_timeLimitCountsWaypoints()
{
    // A grid within 20 minutes on its path length alone, but not with its waypoints' time added
    const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan();
    TagGridItem* const item = tagGridTestItem(plan.get(), tagGridTestAnswer(true, 0.0));
    QVERIFY(item);
    TagGridPath::Params params = tagGridTestGridParams();
    params.laneDirection = TagGridPath::LaneDirection::Across;
    params.widthM = 400.0;
    params.depthM = 400.0;
    params.spacingM = 10.0;
    params.cruiseSpeedMS = 20.0;
    item->createGrid(params);
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));

    const double waypointsS = item->waypointCount() * TagGridPath::TIME_PER_WAYPOINT_S;
    const double pathM = (item->estimatedTimeS() - waypointsS) * params.cruiseSpeedMS;
    const double speed = pathM / (TagGridPath::MAX_GRID_TIME_S - waypointsS / 2.0);
    MissionSettingsItem* const settingsItem = plan->missionController()->visualItems()->value<MissionSettingsItem*>(0);
    QVERIFY(settingsItem);
    settingsItem->speedSection()->flightSpeed()->setRawValue(speed);
    QCOMPARE(item->cruiseSpeed()->rawValue().toDouble(), speed);
    QVERIFY(pathM / speed < TagGridPath::MAX_GRID_TIME_S);
    QVERIFY2(item->gridError().startsWith(QStringLiteral("Grid would take about")), qPrintable(item->gridError()));

    settingsItem->speedSection()->setSpecifyFlightSpeed(false);
    QVERIFY(settingsItem->speedSection()->specifyFlightSpeed());
    QCOMPARE(item->cruiseSpeed()->rawValue().toDouble(), speed);
}

void TagGridTest::_missionItems()
{
    const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan();
    TagGridItem* const item = tagGridTestItem(plan.get(), tagGridTestAnswer(false, 0.0));
    QVERIFY(item);
    TagGridPath::Params params = tagGridTestGridParams();
    params.laneDirection = TagGridPath::LaneDirection::Across;
    item->createGrid(params);
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));
    QObject itemParent;
    const QList<MissionItem*> items = tagGridPlanMissionItems(plan.get(), &itemParent);

    // Home placeholder first (PlanManager drops it for PX4), then consecutive seqs. No RTL, and nothing for a camera.
    QCOMPARE(items.first()->command(), MAV_CMD_NAV_WAYPOINT);
    for (qsizetype i = 0; i < items.count(); i++) {
        QCOMPARE(items[i]->sequenceNumber(), int(i));
        QVERIFY(items[i]->command() != MAV_CMD_NAV_RETURN_TO_LAUNCH);
        QVERIFY(items[i]->command() != MAV_CMD_DO_SET_CAM_TRIGG_DIST);
        QVERIFY(items[i]->command() != MAV_CMD_SET_CAMERA_MODE);
    }

    // The mission start flight speed, as ground speed, then nothing but the grid's waypoints: every point of the
    // flight path after the origin, at the relative altitude
    QCOMPARE(items[1]->command(), MAV_CMD_DO_CHANGE_SPEED);
    QCOMPARE(items[1]->param1(), 1.0);
    QCOMPARE(items[1]->param2(), params.cruiseSpeedMS);
    const QList<QGeoCoordinate> path = item->flightPath();
    QCOMPARE(items.count(), 2 + path.count() - 1);
    QCOMPARE(item->sequenceNumber(), 2);
    QCOMPARE(item->lastSequenceNumber(), int(items.count()) - 1);
    for (qsizetype i = 1; i < path.count(); i++) {
        const MissionItem* const waypoint = items[1 + i];
        QCOMPARE(waypoint->command(), MAV_CMD_NAV_WAYPOINT);
        QCOMPARE(waypoint->frame(), MAV_FRAME_GLOBAL_RELATIVE_ALT);
        QCOMPARE(waypoint->param5(), path[i].latitude());
        QCOMPARE(waypoint->param6(), path[i].longitude());
        QCOMPARE(waypoint->param7(), params.altitudeM);
    }

    // The last item is the waypoint back at the origin, and nothing follows it: completion watches its wire seq
    QCOMPARE(items.last()->param5(), params.origin.latitude());
    QCOMPARE(items.last()->param6(), params.origin.longitude());
}

void TagGridTest::_terrainFollowing()
{
    // QGC's own terrain queries, answered by the flat 10 m unit-test terrain
    const std::unique_ptr<PlanMasterController> plan = tagGridTestFlatPlan();
    QVERIFY(plan);
    TagGridItem* const item = tagGridInsertItem(plan.get(), UnitTestTerrainData::flat10Region.center());
    QVERIFY(item);
    for (const bool along : {true, false}) {
        TagGridPath::Params params = tagGridTestFlatParams(along);
        params.terrainFollow = true;
        // The height above ground is flown, not the relative altitude
        params.altitudeM = 55.0;
        params.heightAboveGroundM = 30.0;
        const double expectedAmslM = UnitTestTerrainData::Flat10Region::amslElevation + params.heightAboveGroundM;
        item->createGrid(params);
        QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));

        // Laid out at once, but not uploadable until QGC has the terrain heights
        QVERIFY(!item->flightPath().isEmpty());
        QCoreApplication::sendPostedEvents(item, QEvent::MetaCall);
        QCOMPARE(item->flightPathSegments()->count(), 0);
        QTRY_COMPARE_WITH_TIMEOUT(plan->missionController()->readyForSaveState(), int(VisualMissionItem::ReadyForSave),
                                  10000);
        QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));

        // Terrain-calculated altitudes: AMSL, in the global frame, for every waypoint, the lead-in, lead-out and
        // return waypoint included. Flat terrain needs none added between them.
        QObject itemParent;
        QList<MissionItem*> items;
        item->appendMissionItems(items, &itemParent);
        QCOMPARE(items.count(), item->flightPath().count() - 1);
        QCOMPARE(item->waypointCount(), int(items.count()));
        for (const MissionItem* const waypoint : std::as_const(items)) {
            QCOMPARE(waypoint->command(), MAV_CMD_NAV_WAYPOINT);
            QCOMPARE(waypoint->frame(), MAV_FRAME_GLOBAL);
            QVERIFY2(std::abs(waypoint->param7() - expectedAmslM) < 0.5,
                     qPrintable(QString::number(waypoint->param7())));
        }
        QCOMPARE(items.last()->param5(), params.origin.latitude());
        QCOMPARE(items.last()->param6(), params.origin.longitude());
    }

    // What QGC's terrain profile draws: the grid's flight-path segments get terrain heights and QGC's own collision
    // flag. 30 m above flat terrain: nothing to mark red.
    const auto segmentsHaveTerrain = [](QmlObjectListModel* segments) {
        if (segments->count() == 0) {
            return false;
        }
        for (int i = 0; i < segments->count(); i++) {
            if (segments->value<FlightPathSegment*>(i)->property("amslTerrainHeights").toList().isEmpty()) {
                return false;
            }
        }
        return true;
    };
    QTRY_VERIFY_WITH_TIMEOUT(segmentsHaveTerrain(item->flightPathSegments()), 10000);
    QVERIFY(!item->terrainCollision());
}

void TagGridTest::_terrainWaypointsCountTowardLimit()
{
    // On sloping terrain, a grid whose corner waypoints alone fit the 20 minute limit by 10 s
    const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan(UnitTestTerrainData::linearSlopeRegion.center());
    TagGridItem* const item = tagGridInsertItem(plan.get(), UnitTestTerrainData::linearSlopeRegion.center());
    QVERIFY(item);
    TagGridPath::Params params = tagGridTestGridParams();
    params.origin = UnitTestTerrainData::linearSlopeRegion.center();
    params.laneDirection = TagGridPath::LaneDirection::Across;
    params.widthM = 500.0;
    params.depthM = 400.0;
    params.turnaroundM = 0.0;
    params.cruiseSpeedMS = 12.0;
    item->createGrid(params);
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));
    const int cornerWaypoints = item->waypointCount();
    const double waypointsS = cornerWaypoints * TagGridPath::TIME_PER_WAYPOINT_S;
    const double pathM = (item->estimatedTimeS() - waypointsS) * params.cruiseSpeedMS;
    constexpr double marginS = 10.0;
    params.cruiseSpeedMS = pathM / (TagGridPath::MAX_GRID_TIME_S - waypointsS - marginS);
    QVERIFY(params.cruiseSpeedMS <= 12.0);

    // With terrain following the waypoints added to follow the slope take it over the limit, once QGC has the
    // terrain heights. The mission's flight speed is set only for a grid which can be flown.
    MissionSettingsItem* const settingsItem = plan->missionController()->visualItems()->value<MissionSettingsItem*>(0);
    QVERIFY(settingsItem);
    const double speedBefore = settingsItem->speedSection()->flightSpeed()->rawValue().toDouble();
    params.terrainFollow = true;
    params.heightAboveGroundM = 30.0;
    item->createGrid(params);
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));
    QTRY_VERIFY_WITH_TIMEOUT(!item->gridError().isEmpty(), TestTimeout::longMs());
    QVERIFY2(item->gridError().startsWith(QStringLiteral("Grid would take about")), qPrintable(item->gridError()));
    QVERIFY(item->waypointCount() > cornerWaypoints);
    QVERIFY(item->estimatedTimeS() > TagGridPath::MAX_GRID_TIME_S);
    QCOMPARE(settingsItem->speedSection()->flightSpeed()->rawValue().toDouble(), speedBefore);
    QCOMPARE(plan->missionController()->readyForSaveState(), int(VisualMissionItem::NotReadyForSaveData));
}

void TagGridTest::_savedPlanFliesSamePath_data()
{
    QTest::addColumn<bool>("along");

    QTest::newRow("along") << true;
    QTest::newRow("across") << false;
}

void TagGridTest::_savedPlanFliesSamePath()
{
    QFETCH(bool, along);

    const std::unique_ptr<PlanMasterController> plan = tagGridTestPlan();
    TagGridItem* const item = tagGridTestItem(plan.get(), tagGridTestAnswer(false, 0.0));
    QVERIFY(item);
    TagGridPath::Params params = tagGridTestGridParams();
    params.laneDirection = along ? TagGridPath::LaneDirection::Along : TagGridPath::LaneDirection::Across;
    item->createGrid(params);
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));
    QObject itemParent;
    const QList<MissionItem*> flown = tagGridPlanMissionItems(plan.get(), &itemParent);

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString planFile = tempDir.filePath(QStringLiteral("tag_grid.plan"));
    QVERIFY(plan->saveToFile(planFile));

    // File → Open, and the recalculations QGC queues after a load
    PlanMasterController reloadedPlan;
    reloadedPlan.setFlyView(false);
    reloadedPlan.start();
    reloadedPlan.loadFromFile(planFile);
    QTRY_COMPARE_WITH_TIMEOUT(reloadedPlan.missionController()->readyForSaveState(),
                              int(VisualMissionItem::ReadyForSave), TestTimeout::mediumMs());
    for (int i = 0; i < 5; i++) {
        QCoreApplication::processEvents();
    }

    // The same mission, the lead-in, lead-out and return waypoint included
    const QList<MissionItem*> reloaded = tagGridPlanMissionItems(&reloadedPlan, &itemParent);
    QCOMPARE(reloaded.count(), flown.count());
    for (qsizetype i = 0; i < flown.count(); i++) {
        const QString where = QStringLiteral("item %1").arg(i);
        QVERIFY2(reloaded[i]->sequenceNumber() == flown[i]->sequenceNumber(), qPrintable(where));
        QVERIFY2(reloaded[i]->command() == flown[i]->command(), qPrintable(where));
        QVERIFY2(reloaded[i]->frame() == flown[i]->frame(), qPrintable(where));
        QVERIFY2(reloaded[i]->param5() == flown[i]->param5(), qPrintable(where));
        QVERIFY2(reloaded[i]->param6() == flown[i]->param6(), qPrintable(where));
        QVERIFY2(reloaded[i]->param7() == flown[i]->param7(), qPrintable(where));
    }

    // A tag grid item itself is never loaded from a file
    QJsonArray saved;
    item->save(saved);
    QVERIFY(!saved.isEmpty());
    QString error;
    QVERIFY(!item->load(saved[0].toObject(), item->sequenceNumber(), error));
    QVERIFY(!error.isEmpty());
}

void TagGridTest::_logLine()
{
    TagGridPath::Params params = tagGridTestGridParams();
    params.headingDeg = 37.456;
    params.altitudeAmslM = 520.44;
    params.maxSpeedMS = 12.0;
    QCOMPARE(TagGridItem::logLine(params, 6, 25, QStringLiteral("6 lanes, about 3.4 min, alt 30 m"), QString()),
             QStringLiteral("Tag Grid: origin 47.3977000, 8.5456000 heading 37.46 alt 30.0 width 100 depth 100 spacing "
                            "20 speed 6 side Left turnaround 15 alternate on terrain off heightAboveGround nan amsl "
                            "520.4 maxSpeed 12 lanes 6 waypoints 25 summary \"6 lanes, about 3.4 min, alt 30 m\" "
                            "direction Along error \"\""));

    params.laneDirection = TagGridPath::LaneDirection::Across;
    params.startSide = TagGridPath::StartSide::Right;
    params.terrainFollow = true;
    params.heightAboveGroundM = 38.0;
    const QString line = TagGridItem::logLine(params, 6, 27, QString(), QStringLiteral("Some error."));
    QVERIFY2(line.contains(QStringLiteral(" side Right ")), qPrintable(line));
    QVERIFY2(line.contains(QStringLiteral(" terrain on heightAboveGround 38.0 ")), qPrintable(line));
    QVERIFY2(line.endsWith(QStringLiteral(" direction Across error \"Some error.\"")), qPrintable(line));
}

UT_REGISTER_TEST(TagGridTest, TestLabel::Unit)
