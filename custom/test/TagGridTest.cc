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
#include "SimpleMissionItem.h"
#include "TagGridItem.h"

namespace {

const QGeoCoordinate tagGridTestOrigin(47.3977, 8.5456);

/// An offline Plan-view plan with its home set, as the Plan view has before a template can be picked
std::unique_ptr<PlanMasterController> tagGridTestPlan()
{
    auto plan = std::make_unique<PlanMasterController>();
    plan->setFlyView(false);
    plan->start();
    plan->missionController()->setHomePosition(tagGridTestOrigin);
    return plan;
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

UT_REGISTER_TEST(TagGridTest, TestLabel::Unit)
