#include "AutoGridSurveyBuilderTest.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <QtCore/QHash>
#include <QtCore/QScopeGuard>
#include <QtCore/QSettings>
#include <QtCore/QtMath>
#include <QtTest/QTest>

#include "AutoGridSurveyBuilder.h"
#include "CameraCalc.h"
#include "FlightPathSegment.h"
#include "MissionController.h"
#include "MissionItem.h"
#include "MissionSettingsItem.h"
#include "PlanMasterController.h"
#include "QGCMapPolygon.h"
#include "QGroundControlQmlGlobal.h"
#include "QmlObjectListModel.h"
#include "SimpleMissionItem.h"
#include "SurveyComplexItem.h"
#include "TerrainTest.h"

namespace {

// Survey converts through a local tangent plane; the cell frame uses great-circle offsets
constexpr double BUILDER_TEST_TOLERANCE_M = 0.5;
// Survey's lanes against y = k·s, both in ground metres (the cell frame, Survey's WGS84 plane)
constexpr double BUILDER_TEST_GROUND_TOLERANCE_M = 0.01;

AutoGridSurvey::Params builderTestParams(double headingDeg = 37.5,
                                         AutoGridSurvey::StartSide side = AutoGridSurvey::StartSide::Left)
{
    AutoGridSurvey::Params params;  // the settings' defaults: 100 × 100 m, 20 m lanes, 15 m turnaround, alternate
    params.laneDirection = AutoGridSurvey::LaneDirection::Across;  // Changes 5 to 8; Along has its own tests
    params.origin = QGeoCoordinate(47.3977, 8.5456);
    params.headingDeg = headingDeg;
    params.altitudeM = 30.0;
    params.startSide = side;
    params.maxSpeedMS = 12.0;
    return params;
}

double builderTestSideSign(AutoGridSurvey::StartSide side)
{
    return (side == AutoGridSurvey::StartSide::Left) ? -1.0 : 1.0;
}

QPointF builderTestCell(const AutoGridSurvey::Params& params, const QVariant& point)
{
    return AutoGridSurvey::coordinateToCell(params.origin, params.headingDeg, point.value<QGeoCoordinate>());
}

/// The first navigation command from index from on (1: after a plan's home placeholder), -1 if none
qsizetype builderTestFirstNavIndex(const QList<MissionItem*>& items, qsizetype from = 1)
{
    for (qsizetype i = from; i < items.count(); i++) {
        if (items[i]->command() < MAV_CMD_NAV_LAST) {
            return i;
        }
    }
    return -1;
}

/// The last navigation command, -1 if none
qsizetype builderTestLastNavIndex(const QList<MissionItem*>& items)
{
    for (qsizetype i = items.count() - 1; i >= 0; i--) {
        if (items[i]->command() < MAV_CMD_NAV_LAST) {
            return i;
        }
    }
    return -1;
}

QPointF builderTestItemCell(const AutoGridSurvey::Params& params, const MissionItem* item)
{
    return AutoGridSurvey::coordinateToCell(params.origin, params.headingDeg,
                                            QGeoCoordinate(item->param5(), item->param6()));
}

/// Change 8: a lead-in or lead-out is never behind the start row (y = 0) or beyond the far row (y = D)
bool builderTestBetweenRows(const AutoGridSurvey::Params& params, const QPointF& cell)
{
    constexpr double toleranceM = 0.01;
    return (cell.y() >= -toleranceM) && (cell.y() <= params.depthM + toleranceM);
}

/// Survey's own items, straight from the survey. The caller owns them (parent).
QList<MissionItem*> builderTestSurveyItems(const AutoGridSurveyBuilder& builder, QObject* parent)
{
    QList<MissionItem*> items;
    builder.survey()->appendMissionItems(items, parent);
    return items;
}

bool builderTestSameItem(const MissionItem* a, const MissionItem* b)
{
    const auto same = [](double x, double y) { return (x == y) || (std::isnan(x) && std::isnan(y)); };
    return (a->command() == b->command()) && (a->frame() == b->frame()) && (a->autoContinue() == b->autoContinue()) &&
           same(a->param1(), b->param1()) && same(a->param2(), b->param2()) && same(a->param3(), b->param3()) &&
           same(a->param4(), b->param4()) && same(a->param5(), b->param5()) && same(a->param6(), b->param6()) &&
           same(a->param7(), b->param7());
}

/// Change 9: lanes along the heading, every other value as builderTestParams
AutoGridSurvey::Params builderTestAlongParams(double headingDeg, AutoGridSurvey::StartSide side, double widthM,
                                              double depthM, double spacingM, bool alternate)
{
    AutoGridSurvey::Params params = builderTestParams(headingDeg, side);
    params.laneDirection = AutoGridSurvey::LaneDirection::Along;
    params.widthM = widthM;
    params.depthM = depthM;
    params.spacingM = spacingM;
    params.alternateTransects = alternate;
    return params;
}

/// Change 9's geometry, from Survey's own points in the cell frame: lanes along ψ, lane k on x = −W/2 + k·s from the
/// start side, every lane from the tap row (y = 0, its near turnaround) to y = D + 2t, Survey's first and last
/// waypoints on the tap row, nothing behind it, and no lead-in or lead-out
void builderTestCheckAlong(const AutoGridSurveyBuilder& builder)
{
    constexpr double toleranceM = AutoGridSurvey::LANE_ROW_TOLERANCE_M;
    constexpr double axisToleranceDeg = 1.0;
    const AutoGridSurvey::Params& params = builder.params();
    QVERIFY2(builder.ready(), qPrintable(builder.error()));
    QVERIFY(AutoGridSurvey::lanesAlong(params));

    const int lanes = qRound(params.widthM / params.spacingM) + 1;
    QCOMPARE(lanes % 2, 0);
    QCOMPARE(builder.laneCount(), lanes);
    const QVariantList points = builder.survey()->visualTransectPoints();
    QCOMPARE(points.count(), lanes * 4);

    const double sigma = builderTestSideSign(params.startSide);
    const double farEnd = params.depthM + 2.0 * params.turnaroundM;
    QList<double> flownX;
    for (int lane = 0; lane < lanes; lane++) {
        QList<QPointF> cells;
        double sumX = 0.0;
        for (int i = 0; i < 4; i++) {
            cells.append(builderTestCell(params, points[lane * 4 + i]));
            sumX += cells.last().x();
        }
        flownX.append(sumX / 4.0);
        // Along ψ: the lane's direction within 1° of the heading (either way)
        const QPointF along = cells[3] - cells[0];
        double axisDeg = qRadiansToDegrees(std::atan2(along.x(), along.y()));
        axisDeg = std::fmod(axisDeg + 270.0, 180.0) - 90.0;
        QVERIFY2(std::abs(axisDeg) <= axisToleranceDeg,
                 qPrintable(QStringLiteral("lane %1 axis %2°").arg(lane).arg(axisDeg)));
        // Turnaround, entry, exit, turnaround: from the tap row to t + D + t, one way or the other
        const bool outward = cells[0].y() < cells[3].y();
        const QList<double> wantY =
            outward ? QList<double>{0.0, params.turnaroundM, params.turnaroundM + params.depthM, farEnd}
                    : QList<double>{farEnd, params.turnaroundM + params.depthM, params.turnaroundM, 0.0};
        for (int i = 0; i < 4; i++) {
            QVERIFY2(
                std::abs(cells[i].y() - wantY[i]) <= toleranceM,
                qPrintable(
                    QStringLiteral("lane %1 point %2 y %3, want %4").arg(lane).arg(i).arg(cells[i].y()).arg(wantY[i])));
        }
        // The lawnmower: the i-th lane flown starts at the tap row when i is even
        QCOMPARE(outward, lane % 2 == 0);
    }

    // Lane k from the start side on x = σ(W/2 − k·s), flown in Survey's order (alternate: 0, 2, 4… then …, 3, 1)
    QList<int> order;
    for (int k = 0; k < lanes; k++) {
        order.append(k);
    }
    if (params.alternateTransects) {
        QList<int> alternate;
        for (int k = 0; k < lanes; k += 2) {
            alternate.append(k);
        }
        for (int k = lanes - 1; k > 0; k--) {
            if (k % 2) {
                alternate.append(k);
            }
        }
        order = alternate;
    }
    for (int i = 0; i < lanes; i++) {
        const double wantX = sigma * (params.widthM / 2.0 - order[i] * params.spacingM);
        QVERIFY2(
            std::abs(flownX[i] - wantX) <= toleranceM,
            qPrintable(
                QStringLiteral("lane flown %1 (k %2) x %3, want %4").arg(i).arg(order[i]).arg(flownX[i]).arg(wantX)));
    }

    // Survey's first and last waypoints on the tap row, the last at the near end (an even lane count)
    QVERIFY(std::abs(builderTestCell(params, points.first()).y()) <= toleranceM);
    QVERIFY(std::abs(builderTestCell(params, points.last()).y()) <= toleranceM);

    // No lead-in or lead-out: the origin, Survey's points, the origin. Nothing behind the tap row.
    QVERIFY(!builder.leadInItem());
    QVERIFY(!builder.leadOutItem());
    const QVariantList path = builder.flightPath();
    QCOMPARE(path.count(), points.count() + 2);
    QCOMPARE(path.first().value<QGeoCoordinate>(), params.origin);
    QCOMPARE(path.last().value<QGeoCoordinate>(), params.origin);
    QCOMPARE(path.mid(1, points.count()), points);
    for (const QVariant& point : path) {
        QVERIFY2(builderTestCell(params, point).y() >= -toleranceM, "a point behind the tap row");
    }

    // The mission: the start items, Survey's items as Survey makes them, then the return waypoint
    const QList<MissionItem*> items = builder.planItems();
    const auto deleteItems = qScopeGuard([&items]() { qDeleteAll(items); });
    QObject surveyParent;
    const QList<MissionItem*> surveyItems = builderTestSurveyItems(builder, &surveyParent);
    const int first = builder.survey()->sequenceNumber();
    QCOMPARE(builderTestFirstNavIndex(items), qsizetype(first));
    QCOMPARE(int(items.count()), first + int(surveyItems.count()) + 1);
    for (qsizetype i = 0; i < surveyItems.count(); i++) {
        QVERIFY2(builderTestSameItem(items[first + i], surveyItems[i]), qPrintable(QString::number(i)));
    }
    QCOMPARE(items.last()->command(), MAV_CMD_NAV_WAYPOINT);
    QCOMPARE(items.last()->param5(), params.origin.latitude());
    QCOMPARE(items.last()->param6(), params.origin.longitude());
}

void builderTestAddHeadingSideRows()
{
    QTest::addColumn<double>("heading");
    QTest::addColumn<int>("side");

    for (const double heading : {0.0, 90.0, 225.0}) {
        QTest::addRow("%g Left", heading) << heading << int(AutoGridSurvey::StartSide::Left);
        QTest::addRow("%g Right", heading) << heading << int(AutoGridSurvey::StartSide::Right);
    }
}

}  // namespace

void AutoGridSurveyBuilderTest::_gridAngle_data()
{
    QTest::addColumn<double>("heading");
    QTest::addColumn<double>("expected");

    QTest::newRow("0") << 0.0 << 90.0;
    QTest::newRow("90") << 90.0 << 180.0;
    QTest::newRow("225") << 225.0 << 315.0;
    QTest::newRow("270") << 270.0 << 0.0;
    QTest::newRow("300") << 300.0 << 30.0;
    QTest::newRow("359.5") << 359.5 << 89.5;
}

void AutoGridSurveyBuilderTest::_gridAngle()
{
    QFETCH(double, heading);
    QFETCH(double, expected);

    QCOMPARE(AutoGridSurvey::gridAngleDeg(heading), expected);
}

void AutoGridSurveyBuilderTest::_polygonAndAngle_data()
{
    builderTestAddHeadingSideRows();
}

void AutoGridSurveyBuilderTest::_polygonAndAngle()
{
    QFETCH(double, heading);
    QFETCH(int, side);

    const AutoGridSurvey::Params params = builderTestParams(heading, static_cast<AutoGridSurvey::StartSide>(side));
    const AutoGridSurveyBuilder builder(params);
    QVERIFY2(builder.ready(), qPrintable(builder.error()));

    // The W × D cell grown by half a spacing front and back (±W/2 at y = −s/2 and y = D + s/2), whichever the side,
    // then moved along y by at most s/2 to put Survey's lanes on the rows (Change 5)
    const QList<QGeoCoordinate> polygon = builder.survey()->surveyAreaPolygon()->coordinateList();
    const double shift = builder.laneShiftM();
    QVERIFY2(std::abs(shift) <= params.spacingM / 2.0, qPrintable(QString::number(shift)));
    const double expectedCorners[][2] = {
        {-50.0, -10.0 + shift}, {50.0, -10.0 + shift}, {50.0, 110.0 + shift}, {-50.0, 110.0 + shift}};
    QCOMPARE(polygon.count(), 4);
    QCOMPARE(builder.polygon().count(), 4);
    for (int i = 0; i < 4; i++) {
        const QGeoCoordinate expected =
            AutoGridSurvey::cellToCoordinate(params.origin, heading, expectedCorners[i][0], expectedCorners[i][1]);
        QVERIFY2(polygon[i].distanceTo(expected) < 0.01, qPrintable(QString::number(i)));
        QCOMPARE(builder.polygon()[i], polygon[i]);
    }

    // Lanes across the heading, along the unshifted polygon's front edge as Survey sees it: ψ + 90 within 0.1°
    const double gridAngle = builder.survey()->gridAngle()->rawValue().toDouble();
    QCOMPARE(gridAngle, AutoGridSurvey::surveyGridAngleDeg(AutoGridSurvey::cellPolygon(params)));
    const double fromNominal = std::remainder(gridAngle - AutoGridSurvey::gridAngleDeg(heading), 360.0);
    QVERIFY2(std::abs(fromNominal) < 0.1, qPrintable(QString::number(fromNominal)));
}

void AutoGridSurveyBuilderTest::_surveyOptions()
{
    const AutoGridSurveyBuilder builder(builderTestParams());
    QVERIFY2(builder.ready(), qPrintable(builder.error()));
    SurveyComplexItem* const survey = builder.survey();

    QCOMPARE(survey->flyAlternateTransects()->rawValue().toBool(), true);
    QCOMPARE(survey->turnAroundDistance()->rawValue().toDouble(), 15.0);
    QCOMPARE(survey->hoverAndCapture()->rawValue().toBool(), false);
    QCOMPARE(survey->refly90Degrees()->rawValue().toBool(), false);
    QVERIFY(survey->cameraCalc()->isManualCamera());
    QCOMPARE(survey->cameraCalc()->adjustedFootprintSide()->rawValue().toDouble(), 20.0);
    QCOMPARE(survey->cameraCalc()->adjustedFootprintFrontal()->rawValue().toDouble(), 0.0);
    QCOMPARE(survey->cameraCalc()->distanceToSurface()->rawValue().toDouble(), 30.0);
    QCOMPARE(survey->cameraCalc()->distanceMode(), QGroundControlQmlGlobal::AltitudeFrameRelative);

    // The settings switch Survey's options, not our own logic
    AutoGridSurvey::Params params = builderTestParams();
    params.alternateTransects = false;
    params.turnaroundM = 0.0;
    const AutoGridSurveyBuilder plain(params);
    QVERIFY2(plain.ready(), qPrintable(plain.error()));
    QCOMPARE(plain.survey()->flyAlternateTransects()->rawValue().toBool(), false);
    QCOMPARE(plain.survey()->turnAroundDistance()->rawValue().toDouble(), 0.0);
    QCOMPARE(plain.survey()->visualTransectPoints().count(), plain.laneCount() * 2);
}

void AutoGridSurveyBuilderTest::_firstTransectOnStartSide_data()
{
    builderTestAddHeadingSideRows();
}

void AutoGridSurveyBuilderTest::_firstTransectOnStartSide()
{
    QFETCH(double, heading);
    QFETCH(int, side);

    const AutoGridSurvey::Params params = builderTestParams(heading, static_cast<AutoGridSurvey::StartSide>(side));
    const AutoGridSurveyBuilder builder(params);
    QVERIFY2(builder.ready(), qPrintable(builder.error()));
    const QVariantList path = builder.flightPath();
    const double sigma = builderTestSideSign(params.startSide);

    // origin → lead-in → turnaround outside the start-side edge → that edge → across the cell, on the lane nearest
    // the origin
    const QPointF turnaround = builderTestCell(params, path[2]);
    const QPointF entry = builderTestCell(params, path[3]);
    const QPointF exit = builderTestCell(params, path[4]);
    QVERIFY2(std::abs(turnaround.x() - sigma * 65.0) < BUILDER_TEST_TOLERANCE_M,
             qPrintable(QString::number(turnaround.x())));
    QVERIFY2(std::abs(entry.x() - sigma * 50.0) < BUILDER_TEST_TOLERANCE_M, qPrintable(QString::number(entry.x())));
    QVERIFY2(std::abs(exit.x() + sigma * 50.0) < BUILDER_TEST_TOLERANCE_M, qPrintable(QString::number(exit.x())));
    // The first lane runs through the Grid tap point (Change 5)
    QVERIFY2(std::abs(entry.y()) <= AutoGridSurvey::LANE_ROW_TOLERANCE_M, qPrintable(QString::number(entry.y())));
    QVERIFY(std::abs(entry.y() - exit.y()) < BUILDER_TEST_TOLERANCE_M);
}

void AutoGridSurveyBuilderTest::_alternateTransectOrder()
{
    for (const bool alternate : {true, false}) {
        AutoGridSurvey::Params params = builderTestParams(142.0);
        params.alternateTransects = alternate;
        const AutoGridSurveyBuilder builder(params);
        QVERIFY2(builder.ready(), qPrintable(builder.error()));

        // Each transect: turnaround, entry, exit, turnaround
        const QVariantList transectPoints = builder.survey()->visualTransectPoints();
        QList<double> laneYs;
        for (qsizetype i = 1; i < transectPoints.count(); i += 4) {
            laneYs.append(builderTestCell(params, transectPoints[i]).y());
        }
        QCOMPARE(laneYs.count(), builder.laneCount());
        QVERIFY(laneYs.count() >= 4);

        QList<double> sorted = laneYs;
        std::sort(sorted.begin(), sorted.end());
        for (qsizetype i = 1; i < sorted.count(); i++) {
            QVERIFY(std::abs(sorted[i] - sorted[i - 1] - params.spacingM) < BUILDER_TEST_TOLERANCE_M);
        }

        // Alternate: out on lanes 0, 2, 4…, back on the ones in between. Otherwise in order from the origin.
        QList<double> expected;
        if (alternate) {
            for (qsizetype i = 0; i < sorted.count(); i += 2) {
                expected.append(sorted[i]);
            }
            for (qsizetype i = sorted.count() - 1; i > 0; i--) {
                if (i % 2) {
                    expected.append(sorted[i]);
                }
            }
        } else {
            expected = sorted;
        }
        QCOMPARE(laneYs, expected);
    }
}

void AutoGridSurveyBuilderTest::_planItems()
{
    const AutoGridSurvey::Params params = builderTestParams();
    const AutoGridSurveyBuilder builder(params);
    QVERIFY2(builder.ready(), qPrintable(builder.error()));
    const QList<MissionItem*> items = builder.planItems();
    const auto deleteItems = qScopeGuard([&items]() { qDeleteAll(items); });
    QVERIFY(items.count() > 4);

    // Home placeholder first (PlanManager drops it for PX4), then consecutive seqs
    QCOMPARE(items.first()->command(), MAV_CMD_NAV_WAYPOINT);
    for (qsizetype i = 0; i < items.count(); i++) {
        QCOMPARE(items[i]->sequenceNumber(), int(i));
        QVERIFY(items[i]->command() != MAV_CMD_NAV_RETURN_TO_LAUNCH);
        QVERIFY(items[i]->command() != MAV_CMD_DO_SET_CAM_TRIGG_DIST);
    }

    // The mission start flight speed, as ground speed
    const auto speedItem = std::find_if(items.cbegin(), items.cend(), [](const MissionItem* item) {
        return item->command() == MAV_CMD_DO_CHANGE_SPEED;
    });
    QVERIFY(speedItem != items.cend());
    QCOMPARE((*speedItem)->param1(), 1.0);
    QCOMPARE((*speedItem)->param2(), params.cruiseSpeedMS);

    // Every waypoint at the latched relative altitude
    for (qsizetype i = 1; i < items.count(); i++) {
        if (items[i]->command() == MAV_CMD_NAV_WAYPOINT) {
            QCOMPARE(items[i]->frame(), MAV_FRAME_GLOBAL_RELATIVE_ALT);
            QCOMPARE(items[i]->param7(), params.altitudeM);
        }
    }

    // The mission start items, then the lead-in as the first navigation item, then Survey's items (Change 6)
    const qsizetype firstNav = builderTestFirstNavIndex(items);
    QVERIFY(firstNav > 0);
    QCOMPARE(items[firstNav]->sequenceNumber(), builder.leadInItem()->sequenceNumber());
    QCOMPARE(items[firstNav]->command(), MAV_CMD_NAV_WAYPOINT);
    QVERIFY((*speedItem)->sequenceNumber() < items[firstNav]->sequenceNumber());
    QCOMPARE(builder.survey()->sequenceNumber(), items[firstNav]->sequenceNumber() + 1);

    // Survey's items, then the lead-out, then the return waypoint (Change 7)
    QObject surveyParent;
    const QList<MissionItem*> surveyItems = builderTestSurveyItems(builder, &surveyParent);
    const MissionItem* const leadOut = items[items.count() - 2];
    QCOMPARE(leadOut->command(), MAV_CMD_NAV_WAYPOINT);
    QCOMPARE(leadOut->sequenceNumber(), builder.leadOutItem()->sequenceNumber());
    QCOMPARE(leadOut->sequenceNumber(), builder.survey()->sequenceNumber() + int(surveyItems.count()));

    // The last item is a waypoint back at the origin, and nothing follows it: completion watches its wire seq
    const MissionItem* last = items.last();
    QCOMPARE(last->command(), MAV_CMD_NAV_WAYPOINT);
    QCOMPARE(last->param5(), params.origin.latitude());
    QCOMPARE(last->param6(), params.origin.longitude());
    QCOMPARE(last->sequenceNumber(), builder.returnItem()->sequenceNumber());
    QCOMPARE(AutoGridSurveyBuilder::finalWireSeq(items), int(items.count()) - 2);
}

void AutoGridSurveyBuilderTest::_surveyItemsUnchanged()
{
    const AutoGridSurveyBuilder builder(builderTestParams(225.0, AutoGridSurvey::StartSide::Right));
    QVERIFY2(builder.ready(), qPrintable(builder.error()));
    const QList<MissionItem*> items = builder.planItems();
    const auto deleteItems = qScopeGuard([&items]() { qDeleteAll(items); });

    // Survey's own items, straight from the survey
    QObject surveyParent;
    QList<MissionItem*> surveyItems;
    builder.survey()->appendMissionItems(surveyItems, &surveyParent);
    QVERIFY(!surveyItems.isEmpty());

    const int first = builder.survey()->sequenceNumber();
    // After Survey's items: the lead-out and the return waypoint
    QCOMPARE(int(items.count()), first + int(surveyItems.count()) + 2);
    for (qsizetype i = 0; i < surveyItems.count(); i++) {
        const MissionItem* expected = surveyItems[i];
        const MissionItem* item = items[first + i];
        QCOMPARE(item->sequenceNumber(), expected->sequenceNumber());
        QCOMPARE(item->command(), expected->command());
        QCOMPARE(item->frame(), expected->frame());
        QCOMPARE(item->param1(), expected->param1());
        QCOMPARE(item->param2(), expected->param2());
        QCOMPARE(item->param3(), expected->param3());
        QVERIFY((item->param4() == expected->param4()) ||
                (std::isnan(item->param4()) && std::isnan(expected->param4())));
        QCOMPARE(item->param5(), expected->param5());
        QCOMPARE(item->param6(), expected->param6());
        QCOMPARE(item->param7(), expected->param7());
        QCOMPARE(item->autoContinue(), expected->autoContinue());
    }
}

void AutoGridSurveyBuilderTest::_surveyItemsWithoutLeadInOut_data()
{
    builderTestAddHeadingSideRows();
}

void AutoGridSurveyBuilderTest::_surveyItemsWithoutLeadInOut()
{
    QFETCH(double, heading);
    QFETCH(int, side);

    for (const bool alternate : {true, false}) {
        AutoGridSurvey::Params params = builderTestParams(heading, static_cast<AutoGridSurvey::StartSide>(side));
        params.alternateTransects = alternate;
        const AutoGridSurveyBuilder builder(params);
        QVERIFY2(builder.ready(), qPrintable(builder.error()));
        QObject itemParent;
        const QList<MissionItem*> withBoth = builderTestSurveyItems(builder, &itemParent);
        const QVariantList pointsWithBoth = builder.survey()->visualTransectPoints();
        QVERIFY(!withBoth.isEmpty());

        // Take the lead-out and the lead-in out of the plan, as if they had never been added: Survey's items don't
        // change, only their sequence numbers move down by one (for the lead-in before them)
        MissionController* const missionController = builder.planMasterController()->missionController();
        QmlObjectListModel* const visualItems = missionController->visualItems();
        const int leadOutIndex = visualItems->indexOf(builder.leadOutItem());
        QCOMPARE(leadOutIndex, visualItems->count() - 2);
        QCOMPARE(visualItems->value<SurveyComplexItem*>(leadOutIndex - 1), builder.survey());
        missionController->removeVisualItem(leadOutIndex);
        const int leadInIndex = visualItems->indexOf(builder.leadInItem());
        QCOMPARE(leadInIndex, 1);
        missionController->removeVisualItem(leadInIndex);
        QCOMPARE(visualItems->value<SurveyComplexItem*>(1), builder.survey());
        QCOMPARE(visualItems->count(), 3);

        const QList<MissionItem*> withNeither = builderTestSurveyItems(builder, &itemParent);
        QCOMPARE(builder.survey()->visualTransectPoints(), pointsWithBoth);
        QCOMPARE(withNeither.count(), withBoth.count());
        for (qsizetype i = 0; i < withBoth.count(); i++) {
            QVERIFY2(builderTestSameItem(withNeither[i], withBoth[i]), qPrintable(QString::number(i)));
            QCOMPARE(withNeither[i]->sequenceNumber(), withBoth[i]->sequenceNumber() - 1);
        }
    }
}

void AutoGridSurveyBuilderTest::_leadIn_data()
{
    QTest::addColumn<double>("heading");
    QTest::addColumn<int>("side");
    QTest::addColumn<bool>("alternate");
    QTest::addColumn<bool>("terrain");
    QTest::addColumn<double>("turnaround");

    const auto addRow = [](double heading, AutoGridSurvey::StartSide side, bool alternate, bool terrain) {
        QTest::addRow("%g %s%s%s", heading, (side == AutoGridSurvey::StartSide::Left) ? "Left" : "Right",
                      alternate ? " alternate" : "", terrain ? " terrain" : "")
            << heading << int(side) << alternate << terrain << 15.0;
    };
    for (const double heading : {0.0, 37.5, 90.0, 142.0, 225.0, 300.0}) {
        for (const auto side : {AutoGridSurvey::StartSide::Left, AutoGridSurvey::StartSide::Right}) {
            for (const bool alternate : {true, false}) {
                addRow(heading, side, alternate, false);
            }
        }
    }
    // Terrain following changes only the altitude: both sides and alternate on and off, without the whole matrix
    // (each terrain build waits about a second for QGC's terrain queries, and the test has ctest's 60 s limit)
    addRow(37.5, AutoGridSurvey::StartSide::Left, true, true);
    addRow(300.0, AutoGridSurvey::StartSide::Right, false, true);
    // No turnaround: Survey's first waypoint is the lane's start on the polygon edge
    QTest::newRow("37.5 Left no turnaround") << 37.5 << int(AutoGridSurvey::StartSide::Left) << true << false << 0.0;
}

void AutoGridSurveyBuilderTest::_leadIn()
{
    QFETCH(double, heading);
    QFETCH(int, side);
    QFETCH(bool, alternate);
    QFETCH(bool, terrain);
    QFETCH(double, turnaround);

    AutoGridSurvey::Params params = builderTestParams(heading, static_cast<AutoGridSurvey::StartSide>(side));
    params.alternateTransects = alternate;
    params.turnaroundM = turnaround;
    if (terrain) {
        // Flat synthetic terrain at 10 m AMSL
        params.origin = UnitTestTerrainData::flat10Region.center();
        params.terrainFollow = true;
        params.heightAboveGroundM = 30.0;
    }
    const AutoGridSurveyBuilder builder(params);
    QTRY_VERIFY_WITH_TIMEOUT(builder.state() != AutoGridSurveyBuilder::State::Building, 10000);
    QVERIFY2(builder.ready(), qPrintable(builder.error()));
    const QList<MissionItem*> items = builder.planItems();
    const auto deleteItems = qScopeGuard([&items]() { qDeleteAll(items); });

    // The first navigation item flown is the lead-in, before every one of Survey's items
    const qsizetype firstNav = builderTestFirstNavIndex(items);
    QVERIFY(firstNav > 0);
    const MissionItem* const leadIn = items[firstNav];
    QCOMPARE(leadIn->command(), MAV_CMD_NAV_WAYPOINT);
    QCOMPARE(leadIn->sequenceNumber(), builder.leadInItem()->sequenceNumber());
    QVERIFY(leadIn->sequenceNumber() < builder.survey()->sequenceNumber());

    // Survey's first waypoint, from Survey's own items
    QObject surveyParent;
    const QList<MissionItem*> surveyItems = builderTestSurveyItems(builder, &surveyParent);
    const qsizetype surveyFirstNav = builderTestFirstNavIndex(surveyItems, 0);
    QVERIFY(surveyFirstNav >= 0);
    const MissionItem* const surveyFirst = surveyItems[surveyFirstNav];
    QCOMPARE(surveyFirst->command(), MAV_CMD_NAV_WAYPOINT);

    // LEAD_IN_AHEAD_M straight ahead of it, along +ψ (Change 7)
    const QPointF leadInCell = builderTestItemCell(params, leadIn);
    const QPointF firstCell = builderTestItemCell(params, surveyFirst);
    const double ahead = leadInCell.y() - firstCell.y();
    const double sideways = firstCell.x() - leadInCell.x();
    QVERIFY2(std::abs(ahead - AutoGridSurvey::LEAD_IN_AHEAD_M) <= 0.5, qPrintable(QString::number(ahead)));
    // Unclamped (D ≥ 10 m): between the start row and the far row anyway (Change 8)
    QVERIFY2(builderTestBetweenRows(params, leadInCell), qPrintable(QString::number(leadInCell.y())));
    QVERIFY2(std::abs(sideways) <= 0.5, qPrintable(QString::number(sideways)));

    // At Survey's first waypoint's altitude: relative, or QGC's terrain-calculated height above terrain
    QCOMPARE(leadIn->frame(), surveyFirst->frame());
    if (terrain) {
        QCOMPARE(builder.leadInItem()->altitudeFrame(), QGroundControlQmlGlobal::AltitudeFrameCalcAboveTerrain);
        QCOMPARE(builder.leadInItem()->altitude()->rawValue().toDouble(), params.heightAboveGroundM);
        const double expectedAmslM = UnitTestTerrainData::Flat10Region::amslElevation + params.heightAboveGroundM;
        QVERIFY2(std::abs(leadIn->param7() - expectedAmslM) < 0.5, qPrintable(QString::number(leadIn->param7())));
    } else {
        QCOMPARE(builder.leadInItem()->altitudeFrame(), QGroundControlQmlGlobal::AltitudeFrameRelative);
    }
    QCOMPARE(leadIn->param7(), surveyFirst->param7());

    // The preview's path goes origin → lead-in → Survey's first waypoint
    const QVariantList path = builder.flightPath();
    QVERIFY(path[1].value<QGeoCoordinate>().distanceTo(QGeoCoordinate(leadIn->param5(), leadIn->param6())) < 0.001);
    QVERIFY(path[2].value<QGeoCoordinate>().distanceTo(QGeoCoordinate(surveyFirst->param5(), surveyFirst->param6())) <
            0.001);
}

void AutoGridSurveyBuilderTest::_leadOut_data()
{
    QTest::addColumn<double>("heading");
    QTest::addColumn<int>("side");
    QTest::addColumn<bool>("alternate");
    QTest::addColumn<bool>("terrain");
    QTest::addColumn<double>("depth");
    QTest::addColumn<double>("spacing");

    const auto addRow = [](double heading, AutoGridSurvey::StartSide side, bool alternate, bool terrain, double depth,
                           double spacing) {
        QTest::addRow("%g %s%s%s D%g s%g", heading, (side == AutoGridSurvey::StartSide::Left) ? "Left" : "Right",
                      alternate ? " alternate" : "", terrain ? " terrain" : "", depth, spacing)
            << heading << int(side) << alternate << terrain << depth << spacing;
    };
    // D 100 and D 80 at s 20: 6 lanes (even) and 5 (odd), one heading in each quadrant
    for (const double heading : {37.5, 142.0, 225.0, 300.0}) {
        for (const auto side : {AutoGridSurvey::StartSide::Left, AutoGridSurvey::StartSide::Right}) {
            for (const bool alternate : {true, false}) {
                for (const double depth : {100.0, 80.0}) {
                    addRow(heading, side, alternate, false, depth, 20.0);
                }
            }
        }
    }
    // Terrain following changes only the altitude: both sides, alternate on and off, even and odd (each terrain build
    // waits about a second for QGC's terrain queries)
    addRow(225.0, AutoGridSurvey::StartSide::Right, true, true, 80.0, 20.0);
    addRow(142.0, AutoGridSurvey::StartSide::Left, false, true, 100.0, 20.0);
}

void AutoGridSurveyBuilderTest::_leadOut()
{
    QFETCH(double, heading);
    QFETCH(int, side);
    QFETCH(bool, alternate);
    QFETCH(bool, terrain);
    QFETCH(double, depth);
    QFETCH(double, spacing);

    AutoGridSurvey::Params params = builderTestParams(heading, static_cast<AutoGridSurvey::StartSide>(side));
    params.alternateTransects = alternate;
    params.depthM = depth;
    params.spacingM = spacing;
    if (terrain) {
        // Flat synthetic terrain at 10 m AMSL
        params.origin = UnitTestTerrainData::flat10Region.center();
        params.terrainFollow = true;
        params.heightAboveGroundM = 30.0;
    }
    const AutoGridSurveyBuilder builder(params);
    QTRY_VERIFY_WITH_TIMEOUT(builder.state() != AutoGridSurveyBuilder::State::Building, 10000);
    QVERIFY2(builder.ready(), qPrintable(builder.error()));
    const QList<MissionItem*> items = builder.planItems();
    const auto deleteItems = qScopeGuard([&items]() { qDeleteAll(items); });
    const int lanes = qRound(depth / spacing) + 1;
    QCOMPARE(builder.laneCount(), lanes);

    // The navigation item just before the return waypoint, the last item, is the lead-out, straight after Survey's
    // items
    QObject surveyParent;
    const QList<MissionItem*> surveyItems = builderTestSurveyItems(builder, &surveyParent);
    const qsizetype leadOutIndex = items.count() - 2;
    const MissionItem* const leadOut = items[leadOutIndex];
    QCOMPARE(leadOut->command(), MAV_CMD_NAV_WAYPOINT);
    QCOMPARE(leadOut->sequenceNumber(), builder.leadOutItem()->sequenceNumber());
    QCOMPARE(leadOut->sequenceNumber(), builder.survey()->sequenceNumber() + int(surveyItems.count()));
    QCOMPARE(items.last()->sequenceNumber(), builder.returnItem()->sequenceNumber());
    QCOMPARE(builderTestLastNavIndex(QList<MissionItem*>(items.cbegin(), items.cend() - 1)), leadOutIndex);

    // Survey's last waypoint (its last turnaround), from Survey's own items
    const qsizetype surveyLastNav = builderTestLastNavIndex(surveyItems);
    QVERIFY(surveyLastNav >= 0);
    const MissionItem* const surveyLast = surveyItems[surveyLastNav];
    QCOMPARE(surveyLast->command(), MAV_CMD_NAV_WAYPOINT);

    // LEAD_OUT_BACK_M back from it, along −ψ
    const QPointF leadOutCell = builderTestItemCell(params, leadOut);
    const QPointF lastCell = builderTestItemCell(params, surveyLast);
    const double back = lastCell.y() - leadOutCell.y();
    const double sideways = lastCell.x() - leadOutCell.x();
    QVERIFY2(std::abs(back - AutoGridSurvey::LEAD_OUT_BACK_M) <= 0.5, qPrintable(QString::number(back)));
    // Unclamped (s ≥ 10 m): between the start row and the far row anyway (Change 8)
    QVERIFY2(builderTestBetweenRows(params, leadOutCell), qPrintable(QString::number(leadOutCell.y())));
    QVERIFY2(std::abs(sideways) <= 0.5, qPrintable(QString::number(sideways)));

    // Survey's last lane is row s with alternate transects (out on 0, 2, 4…, back on …, 3, 1), the far row otherwise.
    // Every lane reverses the one before, so an even lane count ends on the start side.
    const double sigma = builderTestSideSign(params.startSide);
    const double lastRow = alternate ? spacing : (lanes - 1) * spacing;
    const double lastSide = (lanes % 2 == 0) ? sigma : -sigma;
    QVERIFY2(std::abs(leadOutCell.y() - (lastRow - AutoGridSurvey::LEAD_OUT_BACK_M)) <= 0.5,
             qPrintable(QString::number(leadOutCell.y())));
    QVERIFY2(std::abs(leadOutCell.x() - lastSide * (params.widthM / 2.0 + params.turnaroundM)) <= 0.5,
             qPrintable(QString::number(leadOutCell.x())));

    // At Survey's last waypoint's altitude: relative, or QGC's terrain-calculated height above terrain
    QCOMPARE(leadOut->frame(), surveyLast->frame());
    if (terrain) {
        QCOMPARE(builder.leadOutItem()->altitudeFrame(), QGroundControlQmlGlobal::AltitudeFrameCalcAboveTerrain);
        QCOMPARE(builder.leadOutItem()->altitude()->rawValue().toDouble(), params.heightAboveGroundM);
        const double expectedAmslM = UnitTestTerrainData::Flat10Region::amslElevation + params.heightAboveGroundM;
        QVERIFY2(std::abs(leadOut->param7() - expectedAmslM) < 0.5, qPrintable(QString::number(leadOut->param7())));
    } else {
        QCOMPARE(builder.leadOutItem()->altitudeFrame(), QGroundControlQmlGlobal::AltitudeFrameRelative);
    }
    QCOMPARE(leadOut->param7(), surveyLast->param7());

    // The preview's path goes … → Survey's last waypoint → lead-out → origin
    const QVariantList path = builder.flightPath();
    QVERIFY(path.count() >= 4);
    QVERIFY(path[path.count() - 3].value<QGeoCoordinate>().distanceTo(
                QGeoCoordinate(surveyLast->param5(), surveyLast->param6())) < 0.001);
    QVERIFY(path[path.count() - 2].value<QGeoCoordinate>().distanceTo(
                QGeoCoordinate(leadOut->param5(), leadOut->param6())) < 0.001);
    QCOMPARE(path.last().value<QGeoCoordinate>(), params.origin);

    // At s = 2 × 10 m with alternate transects, the legs out and back meet: on the lead-in's spot for an even lane
    // count, its mirror across the cell's centre line (x = 0) for an odd one
    if (alternate && (spacing == AutoGridSurvey::LEAD_IN_AHEAD_M + AutoGridSurvey::LEAD_OUT_BACK_M)) {
        const QPointF leadInCell =
            AutoGridSurvey::coordinateToCell(params.origin, heading, builder.leadInItem()->coordinate());
        if (lanes % 2 == 0) {
            const double apart = builder.leadInItem()->coordinate().distanceTo(builder.leadOutItem()->coordinate());
            QVERIFY2(apart <= 0.5, qPrintable(QString::number(apart)));
        } else {
            QVERIFY2(std::abs(leadInCell.x() + leadOutCell.x()) <= 0.5,
                     qPrintable(QStringLiteral("%1 %2").arg(leadInCell.x()).arg(leadOutCell.x())));
            QVERIFY2(std::abs(leadInCell.y() - leadOutCell.y()) <= 0.5,
                     qPrintable(QStringLiteral("%1 %2").arg(leadInCell.y()).arg(leadOutCell.y())));
        }
    }
}

void AutoGridSurveyBuilderTest::_leadInOutClamped_data()
{
    QTest::addColumn<double>("heading");
    QTest::addColumn<int>("side");
    QTest::addColumn<bool>("alternate");
    QTest::addColumn<double>("depth");
    QTest::addColumn<double>("spacing");

    const auto addRow = [](double heading, AutoGridSurvey::StartSide side, bool alternate, double depth,
                           double spacing) {
        QTest::addRow("%g %s%s D%g s%g", heading, (side == AutoGridSurvey::StartSide::Left) ? "Left" : "Right",
                      alternate ? " alternate" : "", depth, spacing)
            << heading << int(side) << alternate << depth << spacing;
    };
    // The card's smallest grid: D 10 m (gridDepth's minimum), s 2 m (gridLaneSpacing's minimum), 6 lanes
    for (const auto side : {AutoGridSurvey::StartSide::Left, AutoGridSurvey::StartSide::Right}) {
        for (const bool alternate : {true, false}) {
            addRow(37.5, side, alternate, 10.0, 2.0);
        }
    }
    // Below the card's minimum depth (the builder takes it): the lead-in is clamped to the far row
    addRow(142.0, AutoGridSurvey::StartSide::Left, true, 2.0, 2.0);
    addRow(142.0, AutoGridSurvey::StartSide::Right, false, 2.0, 2.0);
    addRow(300.0, AutoGridSurvey::StartSide::Left, true, 4.0, 2.0);
    // s 2 and s 5 with alternate on: the lead-out is clamped to the start row (even and odd lane counts)
    addRow(37.5, AutoGridSurvey::StartSide::Left, true, 20.0, 2.0);
    addRow(37.5, AutoGridSurvey::StartSide::Right, true, 18.0, 2.0);
    addRow(225.0, AutoGridSurvey::StartSide::Left, true, 100.0, 5.0);
    addRow(225.0, AutoGridSurvey::StartSide::Right, true, 20.0, 5.0);
    // s 2 with alternate off: the last row is the far row, so the lead-out isn't clamped
    addRow(37.5, AutoGridSurvey::StartSide::Left, false, 20.0, 2.0);
}

void AutoGridSurveyBuilderTest::_leadInOutClamped()
{
    QFETCH(double, heading);
    QFETCH(int, side);
    QFETCH(bool, alternate);
    QFETCH(double, depth);
    QFETCH(double, spacing);

    AutoGridSurvey::Params params = builderTestParams(heading, static_cast<AutoGridSurvey::StartSide>(side));
    params.alternateTransects = alternate;
    params.depthM = depth;
    params.spacingM = spacing;
    const AutoGridSurveyBuilder builder(params);
    QVERIFY2(builder.ready(), qPrintable(builder.error()));
    const QList<MissionItem*> items = builder.planItems();
    const auto deleteItems = qScopeGuard([&items]() { qDeleteAll(items); });
    QCOMPARE(builder.laneCount(), qRound(depth / spacing) + 1);

    // Still the first NAV item, and the NAV item just before the return waypoint
    const qsizetype firstNav = builderTestFirstNavIndex(items);
    QVERIFY(firstNav > 0);
    QCOMPARE(items[firstNav]->sequenceNumber(), builder.leadInItem()->sequenceNumber());
    QCOMPARE(items[items.count() - 2]->sequenceNumber(), builder.leadOutItem()->sequenceNumber());

    QObject surveyParent;
    const QList<MissionItem*> surveyItems = builderTestSurveyItems(builder, &surveyParent);
    const QPointF firstCell = builderTestItemCell(params, surveyItems[builderTestFirstNavIndex(surveyItems, 0)]);
    const QPointF lastCell = builderTestItemCell(params, surveyItems[builderTestLastNavIndex(surveyItems)]);
    const QPointF leadInCell = builderTestItemCell(params, items[firstNav]);
    const QPointF leadOutCell = builderTestItemCell(params, items[items.count() - 2]);

    // The rule: lead-in y = min(y_first + 10, D), lead-out y = max(y_last − 10, 0); sideways unchanged
    const double leadInY = std::min(firstCell.y() + AutoGridSurvey::LEAD_IN_AHEAD_M, depth);
    const double leadOutY = std::max(lastCell.y() - AutoGridSurvey::LEAD_OUT_BACK_M, 0.0);
    QVERIFY2(std::abs(leadInCell.y() - leadInY) <= 0.01,
             qPrintable(QStringLiteral("%1 vs %2").arg(leadInCell.y()).arg(leadInY)));
    QVERIFY2(std::abs(leadOutCell.y() - leadOutY) <= 0.01,
             qPrintable(QStringLiteral("%1 vs %2").arg(leadOutCell.y()).arg(leadOutY)));
    QVERIFY2(std::abs(leadInCell.x() - firstCell.x()) <= 0.01, qPrintable(QString::number(leadInCell.x())));
    QVERIFY2(std::abs(leadOutCell.x() - lastCell.x()) <= 0.01, qPrintable(QString::number(leadOutCell.x())));

    // Never behind the start row or beyond the far row
    QVERIFY2(builderTestBetweenRows(params, leadInCell), qPrintable(QString::number(leadInCell.y())));
    QVERIFY2(builderTestBetweenRows(params, leadOutCell), qPrintable(QString::number(leadOutCell.y())));

    // The preview path has both, as flown
    const QVariantList path = builder.flightPath();
    QCOMPARE(path[1].value<QGeoCoordinate>(), builder.leadInItem()->coordinate());
    QCOMPARE(path[path.count() - 2].value<QGeoCoordinate>(), builder.leadOutItem()->coordinate());
}

void AutoGridSurveyBuilderTest::_flightPathAndTime()
{
    const AutoGridSurvey::Params params = builderTestParams();
    const AutoGridSurveyBuilder builder(params);
    QVERIFY2(builder.ready(), qPrintable(builder.error()));

    // origin → lead-in → Survey's own path → lead-out → origin
    const QVariantList path = builder.flightPath();
    const QVariantList transectPoints = builder.survey()->visualTransectPoints();
    QCOMPARE(path.count(), transectPoints.count() + 4);
    QCOMPARE(path.first().value<QGeoCoordinate>(), params.origin);
    QCOMPARE(path[1].value<QGeoCoordinate>(), builder.leadInItem()->coordinate());
    QCOMPARE(path[1].value<QGeoCoordinate>(),
             AutoGridSurvey::leadInCoordinate(params, transectPoints.first().value<QGeoCoordinate>()));
    QCOMPARE(path[path.count() - 2].value<QGeoCoordinate>(), builder.leadOutItem()->coordinate());
    QCOMPARE(path[path.count() - 2].value<QGeoCoordinate>(),
             AutoGridSurvey::leadOutCoordinate(params, transectPoints.last().value<QGeoCoordinate>()));
    QCOMPARE(path.last().value<QGeoCoordinate>(), params.origin);
    for (qsizetype i = 0; i < transectPoints.count(); i++) {
        QCOMPARE(path[i + 2], transectPoints[i]);
    }
    QCOMPARE(builder.laneCount(), int(transectPoints.count() / 4));

    double length = 0.0;
    for (qsizetype i = 1; i < path.count(); i++) {
        length += path[i - 1].value<QGeoCoordinate>().distanceTo(path[i].value<QGeoCoordinate>());
    }
    QVERIFY(std::abs(builder.estimatedTimeS() - length / params.cruiseSpeedMS) < 1e-6);
    QCOMPARE(builder.summary(), QStringLiteral("100×100 m, 20 m lanes, ~%1 min, alt 30 m")
                                    .arg(QString::number(length / params.cruiseSpeedMS / 60.0, 'f', 1)));
}

void AutoGridSurveyBuilderTest::_validation_data()
{
    QTest::addColumn<double>("altitude");
    QTest::addColumn<double>("depth");
    QTest::addColumn<double>("spacing");
    QTest::addColumn<double>("speed");
    QTest::addColumn<QString>("error");

    QTest::newRow("defaults") << 30.0 << 100.0 << 20.0 << 6.0 << QString();
    QTest::newRow("altitude 10") << 10.0 << 100.0 << 20.0 << 6.0 << QString();
    QTest::newRow("altitude 9.9") << 9.9 << 100.0 << 20.0 << 6.0 << QStringLiteral("Altitude must be at least 10 m");
    QTest::newRow("spacing over depth") << 30.0 << 50.0 << 80.0 << 6.0
                                        << QStringLiteral("Lane spacing must not be more than the grid depth");
    QTest::newRow("speed over MPC_XY_VEL_MAX")
        << 30.0 << 100.0 << 20.0 << 12.5 << QStringLiteral("above the vehicle maximum of 12 m/s");
    QTest::newRow("over 20 min") << 30.0 << 500.0 << 4.0 << 6.0 << QStringLiteral("Grid would take about");
}

void AutoGridSurveyBuilderTest::_lanesOnIntendedRows_data()
{
    QTest::addColumn<double>("heading");
    QTest::addColumn<double>("depth");
    QTest::addColumn<double>("spacing");
    QTest::addColumn<int>("side");
    QTest::addColumn<bool>("alternate");

    const std::pair<double, double> depthSpacings[] = {{100.0, 20.0}, {80.0, 20.0}, {125.0, 25.0}, {60.0, 30.0}};
    for (const double heading : {0.0, 37.5, 90.0, 142.0, 225.0, 300.0}) {
        for (const auto& [depth, spacing] : depthSpacings) {
            for (const AutoGridSurvey::StartSide side :
                 {AutoGridSurvey::StartSide::Left, AutoGridSurvey::StartSide::Right}) {
                for (const bool alternate : {true, false}) {
                    QTest::addRow("%g %g/%g %s %s", heading, depth, spacing,
                                  (side == AutoGridSurvey::StartSide::Left) ? "Left" : "Right",
                                  alternate ? "alternate" : "in order")
                        << heading << depth << spacing << int(side) << alternate;
                }
            }
        }
    }
}

void AutoGridSurveyBuilderTest::_lanesOnIntendedRows()
{
    QFETCH(double, heading);
    QFETCH(double, depth);
    QFETCH(double, spacing);
    QFETCH(int, side);
    QFETCH(bool, alternate);

    AutoGridSurvey::Params params = builderTestParams(heading, static_cast<AutoGridSurvey::StartSide>(side));
    params.depthM = depth;
    params.spacingM = spacing;
    params.alternateTransects = alternate;
    const AutoGridSurveyBuilder builder(params);
    QVERIFY2(builder.ready(), qPrintable(builder.error()));

    // D/s + 1 lanes (6 for 100 m at 20 m), lane k within 1 m of y = k·s: the first one through the Grid tap point
    const int expectedLanes = qRound(depth / spacing) + 1;
    QCOMPARE(builder.laneCount(), expectedLanes);
    const QVariantList transectPoints = builder.survey()->visualTransectPoints();
    QList<double> laneYs;
    for (qsizetype i = 1; i < transectPoints.count(); i += 4) {
        // Both ends of the lane, entry and exit
        laneYs.append(builderTestCell(params, transectPoints[i]).y());
        laneYs.append(builderTestCell(params, transectPoints[i + 1]).y());
    }
    std::sort(laneYs.begin(), laneYs.end());
    QCOMPARE(laneYs.count(), 2 * expectedLanes);
    for (qsizetype i = 0; i < laneYs.count(); i++) {
        const qsizetype k = i / 2;
        QVERIFY2(std::abs(laneYs[i] - k * spacing) <= AutoGridSurvey::LANE_ROW_TOLERANCE_M,
                 qPrintable(QStringLiteral("lane %1 at %2").arg(k).arg(laneYs[i])));
    }
    QCOMPARE(builder.laneRows().count(), expectedLanes);
}

void AutoGridSurveyBuilderTest::_lanesOnRowsSweep()
{
    // Every 15° of heading, with the settings' extremes: the deepest grid (narrow, for the time limit), the widest, the
    // finest spacing, and a square one. Exactly D/s + 1 lanes, each on its row in ground metres.
    struct Size
    {
        double widthM;
        double depthM;
        double spacingM;
    };

    const Size sizes[] = {{20.0, 500.0, 20.0}, {500.0, 60.0, 20.0}, {10.0, 30.0, 2.0}, {120.0, 120.0, 20.0}};
    int flights = 0;
    for (double heading = 0.0; heading < 360.0; heading += 15.0) {
        for (const Size& size : sizes) {
            AutoGridSurvey::Params params = builderTestParams(
                heading, (flights % 2) ? AutoGridSurvey::StartSide::Left : AutoGridSurvey::StartSide::Right);
            params.widthM = size.widthM;
            params.depthM = size.depthM;
            params.spacingM = size.spacingM;
            params.alternateTransects = (flights % 3) != 0;
            flights++;
            const QString where = QStringLiteral("ψ %1, %2 × %3 m, s %4")
                                      .arg(heading)
                                      .arg(size.widthM)
                                      .arg(size.depthM)
                                      .arg(size.spacingM);
            const AutoGridSurveyBuilder builder(params);
            QVERIFY2(builder.ready(), qPrintable(where + QStringLiteral(": ") + builder.error()));
            const QList<double> rows = builder.laneRows();
            QVERIFY2(rows.count() == qRound(size.depthM / size.spacingM) + 1, qPrintable(where));
            QCOMPARE(builder.laneCount(), rows.count());
            for (qsizetype k = 0; k < rows.count(); k++) {
                QVERIFY2(std::abs(rows[k] - k * size.spacingM) < BUILDER_TEST_GROUND_TOLERANCE_M,
                         qPrintable(where + QStringLiteral(": lane %1 at %2").arg(k).arg(rows[k])));
            }
        }
    }
}

void AutoGridSurveyBuilderTest::_laneOnEdgeWidensPolygon()
{
    // At 45° a 100 × 80 m grid with 20 m lanes has Survey's lanes exactly half a spacing from the origin (bounding box
    // diagonal 200 m, 0.75 × 200 = 150 ≡ s/2): moved either way, a lane would lie on the polygon's front or back edge
    for (const double heading : {45.0, 135.0, 225.0, 315.0}) {
        AutoGridSurvey::Params params = builderTestParams(heading);
        params.depthM = 80.0;
        const AutoGridSurveyBuilder builder(params);
        QVERIFY2(builder.ready(), qPrintable(builder.error()));
        QCOMPARE(builder.extraWidthM(), AutoGridSurvey::LANE_EDGE_WIDTH_NUDGE_M);
        const QList<double> rows = builder.laneRows();
        QCOMPARE(rows.count(), 5);
        for (qsizetype k = 0; k < rows.count(); k++) {
            QVERIFY2(std::abs(rows[k] - k * 20.0) < BUILDER_TEST_GROUND_TOLERANCE_M,
                     qPrintable(QStringLiteral("ψ %1 lane %2 at %3").arg(heading).arg(k).arg(rows[k])));
        }
        // The lanes now clear both edges, and the polygon is 25 cm wider each side
        QVERIFY2(std::abs(builder.laneShiftM()) < 10.0 - 0.005, qPrintable(QString::number(builder.laneShiftM())));
        const QPointF frontRight = builderTestCell(params, QVariant::fromValue(builder.polygon()[1]));
        QVERIFY2(std::abs(frontRight.x() - 50.25) < 1e-6, qPrintable(QString::number(frontRight.x())));
    }

    // Away from a tie the polygon is W wide
    const AutoGridSurveyBuilder plain(builderTestParams(45.0));
    QVERIFY2(plain.ready(), qPrintable(plain.error()));
    QCOMPARE(plain.extraWidthM(), 0.0);
}

void AutoGridSurveyBuilderTest::_heightAboveGroundValidation()
{
    AutoGridSurvey::Params params = builderTestParams();
    params.origin = UnitTestTerrainData::flat10Region.center();
    params.terrainFollow = true;

    // The altitude rule applies to the height above ground, and the relative altitude doesn't matter
    params.altitudeM = 5.0;
    params.heightAboveGroundM = 9.9;
    QVERIFY(AutoGridSurvey::validate(params).startsWith(QStringLiteral("Height above ground must be at least 10 m")));
    params.heightAboveGroundM = 10.0;
    QVERIFY2(AutoGridSurvey::validate(params).isEmpty(), qPrintable(AutoGridSurvey::validate(params)));
    params.heightAboveGroundM = qQNaN();
    QCOMPARE(AutoGridSurvey::validate(params), QStringLiteral("The height above ground isn't known."));

    // Without terrain following the height above ground is ignored
    params.terrainFollow = false;
    params.altitudeM = 30.0;
    QVERIFY(AutoGridSurvey::validate(params).isEmpty());
    QCOMPARE(AutoGridSurvey::flightAltitudeM(params), 30.0);
}

void AutoGridSurveyBuilderTest::_planViewSurveyDefaultsRestored()
{
    // The Plan view's remembered Survey options, as a user might have left them
    QSettings settings;
    settings.beginGroup(QString::fromLatin1(SurveyComplexItem::settingsGroup));
    QHash<QString, QVariant> original;
    for (const QString& key : settings.allKeys()) {
        original.insert(key, settings.value(key));
    }
    const auto restoreOriginal = qScopeGuard([&settings, &original]() {
        settings.remove(QString());
        for (auto it = original.cbegin(); it != original.cend(); ++it) {
            settings.setValue(it.key(), it.value());
        }
    });
    settings.remove(QString());
    settings.setValue(QStringLiteral("GridAngle"), 12.5);
    settings.setValue(QStringLiteral("TurnAroundDistanceMultiRotor"), 3.0);
    settings.setValue(QStringLiteral("FlyAlternateTransects"), false);
    settings.setValue(QStringLiteral("AdjustedFootprintSide"), 7.0);
    settings.setValue(QStringLiteral("DistanceToSurface"), 44.0);
    settings.setValue(QStringLiteral("CameraName"), QStringLiteral("Some camera"));
    QHash<QString, QVariant> userDefaults;
    for (const QString& key : settings.allKeys()) {
        userDefaults.insert(key, settings.value(key));
    }

    const auto readBack = [&settings]() {
        QHash<QString, QVariant> values;
        for (const QString& key : settings.allKeys()) {
            values.insert(key, settings.value(key));
        }
        return values;
    };

    // Relative and terrain-following builds both write every option as they set it, and put them all back
    for (const bool terrain : {false, true}) {
        AutoGridSurvey::Params params = builderTestParams(225.0);
        params.origin = UnitTestTerrainData::flat10Region.center();
        params.terrainFollow = terrain;
        params.heightAboveGroundM = 40.0;
        AutoGridSurveyBuilder builder(params);
        QTRY_VERIFY_WITH_TIMEOUT(builder.state() != AutoGridSurveyBuilder::State::Building, 10000);
        QVERIFY2(builder.ready(), qPrintable(builder.error()));
        QCOMPARE(readBack(), userDefaults);

        // The survey itself keeps the Auto Grid's values
        QCOMPARE(builder.survey()->gridAngle()->rawValue().toDouble(),
                 AutoGridSurvey::surveyGridAngleDeg(AutoGridSurvey::cellPolygon(params)));
        QCOMPARE(builder.survey()->turnAroundDistance()->rawValue().toDouble(), 15.0);
        QCOMPARE(builder.survey()->flyAlternateTransects()->rawValue().toBool(), true);
        QCOMPARE(builder.survey()->cameraCalc()->adjustedFootprintSide()->rawValue().toDouble(), 20.0);
    }

    // A failed build puts them back too
    AutoGridSurvey::Params tooLong = builderTestParams();
    tooLong.depthM = 500.0;
    tooLong.spacingM = 4.0;
    const AutoGridSurveyBuilder failed(tooLong);
    QCOMPARE(failed.state(), AutoGridSurveyBuilder::State::Failed);
    QCOMPARE(readBack(), userDefaults);

    // With no remembered options, none are left behind
    settings.remove(QString());
    const AutoGridSurveyBuilder fresh(builderTestParams());
    QVERIFY(fresh.ready());
    QVERIFY(settings.allKeys().isEmpty());
}

void AutoGridSurveyBuilderTest::_validation()
{
    QFETCH(double, altitude);
    QFETCH(double, depth);
    QFETCH(double, spacing);
    QFETCH(double, speed);
    QFETCH(QString, error);

    AutoGridSurvey::Params params = builderTestParams();
    params.altitudeM = altitude;
    params.depthM = depth;
    params.spacingM = spacing;
    params.cruiseSpeedMS = speed;
    const AutoGridSurveyBuilder builder(params);

    if (error.isEmpty()) {
        QVERIFY2(builder.ready(), qPrintable(builder.error()));
    } else {
        QCOMPARE(builder.state(), AutoGridSurveyBuilder::State::Failed);
        QVERIFY2(builder.error().contains(error), qPrintable(builder.error()));
        QVERIFY(builder.planItems().isEmpty());
    }
}

void AutoGridSurveyBuilderTest::_terrainFollowing()
{
    // Flat synthetic terrain at 10 m AMSL
    AutoGridSurvey::Params params = builderTestParams();
    params.origin = UnitTestTerrainData::flat10Region.center();
    params.terrainFollow = true;
    // The height above ground is flown, not the relative altitude
    params.altitudeM = 55.0;
    params.heightAboveGroundM = 30.0;
    const double expectedAmslM = UnitTestTerrainData::Flat10Region::amslElevation + params.heightAboveGroundM;

    AutoGridSurveyBuilder builder(params);
    QCOMPARE(builder.state(), AutoGridSurveyBuilder::State::Building);
    QVERIFY(!builder.flightPath().isEmpty());
    QVERIFY(builder.planItems().isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(builder.state() != AutoGridSurveyBuilder::State::Building, 10000);
    QVERIFY2(builder.ready(), qPrintable(builder.error()));
    QCOMPARE(builder.survey()->cameraCalc()->distanceMode(), QGroundControlQmlGlobal::AltitudeFrameCalcAboveTerrain);
    QCOMPARE(builder.survey()->cameraCalc()->distanceToSurface()->rawValue().toDouble(), 30.0);
    QVERIFY(builder.summary().endsWith(QStringLiteral("alt 30 m above terrain")));

    // QGC's terrain-calculated altitudes: AMSL, in the global frame, for the survey and the return waypoint
    const QList<MissionItem*> items = builder.planItems();
    const auto deleteItems = qScopeGuard([&items]() { qDeleteAll(items); });
    int waypoints = 0;
    for (qsizetype i = 1; i < items.count(); i++) {
        if (items[i]->command() == MAV_CMD_NAV_WAYPOINT) {
            waypoints++;
            QCOMPARE(items[i]->frame(), MAV_FRAME_GLOBAL);
            QVERIFY2(std::abs(items[i]->param7() - expectedAmslM) < 0.5,
                     qPrintable(QString::number(items[i]->param7())));
        }
    }
    QVERIFY(waypoints > builder.laneCount() * 2);
    QCOMPARE(items.last()->command(), MAV_CMD_NAV_WAYPOINT);
    QCOMPARE(items.last()->param5(), params.origin.latitude());
    QCOMPARE(items.last()->param6(), params.origin.longitude());

    // What QGC's terrain profile draws: the plan's flight-path segments, the survey's and the legs between items,
    // get terrain heights (Plan-view mode queries them) and QGC's own collision flag
    const auto segmentsHaveTerrain = [](QmlObjectListModel* segments) {
        if (segments->count() == 0) {
            return false;
        }
        for (int i = 0; i < segments->count(); i++) {
            const FlightPathSegment* segment = segments->value<FlightPathSegment*>(i);
            if (segment->property("amslTerrainHeights").toList().isEmpty()) {
                return false;
            }
        }
        return true;
    };
    MissionController* const missionController = builder.planMasterController()->missionController();
    QTRY_VERIFY_WITH_TIMEOUT(segmentsHaveTerrain(builder.survey()->flightPathSegments()), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(segmentsHaveTerrain(missionController->simpleFlightPathSegments()), 10000);
    // 30 m above flat terrain: nothing for the profile to mark red
    QVERIFY(!builder.survey()->terrainCollision());
}

void AutoGridSurveyBuilderTest::_terrainTimeoutFails()
{
    AutoGridSurvey::Params params = builderTestParams();
    params.origin = UnitTestTerrainData::flat10Region.center();
    params.terrainFollow = true;
    params.heightAboveGroundM = 30.0;

    // Shorter than QGC's terrain query debounce: the heights can't arrive in time
    AutoGridSurveyBuilder builder(params, nullptr, 1 /* terrainTimeoutMsecs */);
    QTRY_COMPARE_WITH_TIMEOUT(builder.state(), AutoGridSurveyBuilder::State::Failed, 5000);
    QVERIFY2(builder.error().contains(QStringLiteral("Terrain data isn't available")), qPrintable(builder.error()));
    QVERIFY(builder.planItems().isEmpty());
}

UT_REGISTER_TEST(AutoGridSurveyBuilderTest, TestLabel::Unit)

void AutoGridSurveyBuilderTest::_plannedHomeAltitude()
{
    // Change 9: without terrain following, QGC's terrain profile draws relative altitudes above the vehicle's home
    // altitude (AMSL at the tap − relative altitude), not above the terrain at the tap point
    for (const AutoGridSurvey::LaneDirection direction :
         {AutoGridSurvey::LaneDirection::Across, AutoGridSurvey::LaneDirection::Along}) {
        AutoGridSurvey::Params params = builderTestParams();
        params.laneDirection = direction;
        params.origin = UnitTestTerrainData::flat10Region.center();
        params.altitudeAmslM = 152.4;
        const AutoGridSurveyBuilder builder(params);
        QVERIFY2(builder.ready(), qPrintable(builder.error()));
        MissionController* const missionController = builder.planMasterController()->missionController();
        auto* const settingsItem = missionController->visualItems()->value<MissionSettingsItem*>(0);
        QVERIFY(settingsItem);
        QCOMPARE(settingsItem->plannedHomePositionAltitude()->rawValue().toDouble(), 152.4 - 30.0);
        // QGC's terrain at the home coordinate (10 m here) arrives later and doesn't replace it
        QTRY_VERIFY_WITH_TIMEOUT(std::isfinite(settingsItem->terrainAltitude()), 10000);
        QCOMPARE(settingsItem->plannedHomePositionAltitude()->rawValue().toDouble(), 152.4 - 30.0);
        // So the survey's relative altitude is drawn at the vehicle's AMSL altitude at the tap
        QCOMPARE(builder.returnItem()->amslEntryAlt(), 152.4);
    }
}

void AutoGridSurveyBuilderTest::_alongLanes_data()
{
    QTest::addColumn<double>("heading");
    QTest::addColumn<int>("side");
    QTest::addColumn<double>("width");
    QTest::addColumn<double>("depth");
    QTest::addColumn<double>("spacing");
    QTest::addColumn<bool>("alternate");

    struct Size
    {
        double width;
        double depth;
        double spacing;
    };

    // 6 lanes (the default), 4 lanes, and the card's smallest: 10 m wide at 2 m spacing (6 lanes) and 10 m long
    const Size sizes[] = {{100.0, 100.0, 20.0}, {60.0, 60.0, 20.0}, {10.0, 10.0, 2.0}};
    for (const double heading : {0.0, 142.0, 300.0}) {
        for (const int side : {int(AutoGridSurvey::StartSide::Left), int(AutoGridSurvey::StartSide::Right)}) {
            for (const bool alternate : {true, false}) {
                for (const Size& size : sizes) {
                    QTest::addRow("%g %s %s W%g D%g s%g", heading, side ? "Right" : "Left",
                                  alternate ? "alternate" : "in order", size.width, size.depth, size.spacing)
                        << heading << side << size.width << size.depth << size.spacing << alternate;
                }
            }
        }
    }
    // 8 lanes, a lane length that isn't a multiple of the spacing, two more headings
    for (const double heading : {37.5, 225.0}) {
        for (const int side : {int(AutoGridSurvey::StartSide::Left), int(AutoGridSurvey::StartSide::Right)}) {
            QTest::addRow("%g %s W140 D85 s20", heading, side ? "Right" : "Left")
                << heading << side << 140.0 << 85.0 << 20.0 << true;
        }
    }
}

void AutoGridSurveyBuilderTest::_alongLanes()
{
    QFETCH(double, heading);
    QFETCH(int, side);
    QFETCH(double, width);
    QFETCH(double, depth);
    QFETCH(double, spacing);
    QFETCH(bool, alternate);

    const AutoGridSurveyBuilder builder(builderTestAlongParams(heading, static_cast<AutoGridSurvey::StartSide>(side),
                                                               width, depth, spacing, alternate));
    builderTestCheckAlong(builder);
    if (QTest::currentTestFailed()) {
        return;
    }
    // Survey's grid angle: the heading itself, as near as Survey's plane allows
    double angleError =
        std::fmod(builder.survey()->gridAngle()->rawValue().toDouble() - heading + 540.0, 360.0) - 180.0;
    angleError = std::fmod(angleError + 270.0, 180.0) - 90.0;
    QVERIFY2(std::abs(angleError) < 0.2, qPrintable(QString::number(angleError)));
}

void AutoGridSurveyBuilderTest::_alongValidation_data()
{
    QTest::addColumn<double>("width");
    QTest::addColumn<double>("spacing");
    QTest::addColumn<QString>("error");

    const QString odd =
        QStringLiteral("With lanes along the heading the width must be an odd number of lane spacings.");
    // 5 lanes: the last would end at the far end
    QTest::newRow("W80 s20, 5 lanes") << 80.0 << 20.0 << odd;
    QTest::newRow("W90 s20, not whole") << 90.0 << 20.0 << odd;
    QTest::newRow("W10 s20") << 10.0 << 20.0 << QStringLiteral("Lane spacing must not be more than the grid width.");
}

void AutoGridSurveyBuilderTest::_alongValidation()
{
    QFETCH(double, width);
    QFETCH(double, spacing);
    QFETCH(QString, error);

    const AutoGridSurvey::Params params =
        builderTestAlongParams(0.0, AutoGridSurvey::StartSide::Left, width, 100.0, spacing, true);
    QCOMPARE(AutoGridSurvey::validate(params), error);
    const AutoGridSurveyBuilder builder(params);
    QCOMPARE(builder.state(), AutoGridSurveyBuilder::State::Failed);
    QCOMPARE(builder.error(), error);
}

void AutoGridSurveyBuilderTest::_alongLaneOnEdge()
{
    // Change 5's tie, along the heading. At 45° the (W + s) × D polygon's bounding box has diagonal W + s + D, and
    // Survey's first line is 0.75 × that before the centre, the edges (W + s)/2 either side of it. With W 100 and s 20
    // a lane is on an edge when 0.75 × (120 + D) is a multiple of 20: D 120. The polygon is then lengthened at its far
    // end, which moves the lanes off the edges, and every lane stays on its row.
    for (const double depth : {100.0, 120.0}) {
        const AutoGridSurveyBuilder builder(
            builderTestAlongParams(45.0, AutoGridSurvey::StartSide::Left, 100.0, depth, 20.0, true));
        QCOMPARE(builder.extraWidthM(), (depth == 120.0) ? AutoGridSurvey::LANE_EDGE_WIDTH_NUDGE_M : 0.0);
        builderTestCheckAlong(builder);
        if (QTest::currentTestFailed()) {
            return;
        }
        const QList<double> rows = builder.laneRows();
        for (qsizetype k = 0; k < rows.count(); k++) {
            QVERIFY(std::abs(rows[k] - k * 20.0) <= AutoGridSurvey::LANE_ROW_TOLERANCE_M);
        }
    }
}

void AutoGridSurveyBuilderTest::_alongTerrainFollowing()
{
    // Flat synthetic terrain at 10 m AMSL
    for (const AutoGridSurvey::StartSide side : {AutoGridSurvey::StartSide::Left, AutoGridSurvey::StartSide::Right}) {
        AutoGridSurvey::Params params = builderTestAlongParams(142.0, side, 100.0, 100.0, 20.0, true);
        params.origin = UnitTestTerrainData::flat10Region.center();
        params.terrainFollow = true;
        params.altitudeM = 55.0;
        params.heightAboveGroundM = 30.0;
        const double expectedAmslM = UnitTestTerrainData::Flat10Region::amslElevation + params.heightAboveGroundM;

        AutoGridSurveyBuilder builder(params);
        QTRY_VERIFY_WITH_TIMEOUT(builder.state() != AutoGridSurveyBuilder::State::Building, 10000);
        builderTestCheckAlong(builder);
        if (QTest::currentTestFailed()) {
            return;
        }
        const QList<MissionItem*> items = builder.planItems();
        const auto deleteItems = qScopeGuard([&items]() { qDeleteAll(items); });
        for (qsizetype i = 1; i < items.count(); i++) {
            if (items[i]->command() == MAV_CMD_NAV_WAYPOINT) {
                QCOMPARE(items[i]->frame(), MAV_FRAME_GLOBAL);
                QVERIFY(std::abs(items[i]->param7() - expectedAmslM) < 0.5);
            }
        }
    }
}
