#include "TagGridPathTest.h"

#include <algorithm>
#include <cmath>

#include <QtCore/QPointF>
#include <QtCore/QtNumeric>
#include <QtTest/QTest>

#include "TagGridPath.h"

namespace {

// Lane ends are laid out in the cell frame, and come back from lat/lon to well under a millimetre
constexpr double PATH_TEST_CELL_TOLERANCE_M = 0.001;
// Turnarounds are laid out on QGeoCoordinate's sphere, ~0.3 % from the cell frame's plane: 4.5 cm in 15 m
constexpr double PATH_TEST_TURNAROUND_TOLERANCE_M = 0.1;

TagGridPath::Params pathTestParams(bool along, double headingDeg = 37.5,
                                   TagGridPath::StartSide side = TagGridPath::StartSide::Left)
{
    TagGridPath::Params params;  // the settings' defaults: 100 × 100 m, 20 m lanes, 15 m turnaround, alternate
    params.laneDirection = along ? TagGridPath::LaneDirection::Along : TagGridPath::LaneDirection::Across;
    params.origin = QGeoCoordinate(47.3977, 8.5456);
    params.headingDeg = headingDeg;
    params.altitudeM = 30.0;
    params.startSide = side;
    params.maxSpeedMS = 12.0;
    return params;
}

QPointF pathTestCell(const TagGridPath::Params& params, const QGeoCoordinate& coordinate)
{
    return TagGridPath::coordinateToCell(params.origin, params.headingDeg, coordinate);
}

double pathTestSideSign(const TagGridPath::Params& params)
{
    return (params.startSide == TagGridPath::StartSide::Left) ? -1.0 : 1.0;
}

/// The lanes in the order flown: all of them, or out on 0, 2, 4… and back on …, 3, 1
QList<int> pathTestOrder(int count, bool alternate)
{
    QList<int> order;
    if (!alternate) {
        for (int k = 0; k < count; k++) {
            order.append(k);
        }
        return order;
    }
    for (int k = 0; k < count; k += 2) {
        order.append(k);
    }
    for (int k = count - 1; k > 0; k--) {
        if (k % 2) {
            order.append(k);
        }
    }
    return order;
}

/// A lane's own points: without the lead-in, lead-out and return waypoint
TagGridPath::Lane pathTestLanePoints(const TagGridPath::Lane& lane)
{
    TagGridPath::Lane points;
    for (const TagGridPath::Point& point : lane) {
        if ((point.type != TagGridPath::PointType::LeadIn) && (point.type != TagGridPath::PointType::LeadOut) &&
            (point.type != TagGridPath::PointType::Return)) {
            points.append(point);
        }
    }
    return points;
}

bool pathTestNear(const QPointF& cell, double x, double y, double toleranceM)
{
    return (std::abs(cell.x() - x) <= toleranceM) && (std::abs(cell.y() - y) <= toleranceM);
}

}  // namespace

void TagGridPathTest::_cellPolygon_data()
{
    QTest::addColumn<bool>("along");
    QTest::addColumn<double>("heading");

    for (const double heading : {0.0, 90.0, 225.0}) {
        QTest::addRow("across %g", heading) << false << heading;
        QTest::addRow("along %g", heading) << true << heading;
    }
}

void TagGridPathTest::_cellPolygon()
{
    QFETCH(bool, along);
    QFETCH(double, heading);

    const TagGridPath::Params params = pathTestParams(along, heading);
    // Half a spacing beyond the outer lanes: across the heading front and back of the 100 × 100 m cell, along it
    // left and right of it, from the end of the near turnaround
    const QList<QPointF> expected = along
                                        ? QList<QPointF>{{60.0, 15.0}, {60.0, 115.0}, {-60.0, 115.0}, {-60.0, 15.0}}
                                        : QList<QPointF>{{-50.0, -10.0}, {50.0, -10.0}, {50.0, 110.0}, {-50.0, 110.0}};
    const QList<QGeoCoordinate> polygon = TagGridPath::cellPolygon(params);
    QCOMPARE(polygon.count(), expected.count());
    for (qsizetype i = 0; i < polygon.count(); i++) {
        QVERIFY2(pathTestNear(pathTestCell(params, polygon[i]), expected[i].x(), expected[i].y(),
                              PATH_TEST_CELL_TOLERANCE_M),
                 qPrintable(QString::number(i)));
    }
}

void TagGridPathTest::_validation_data()
{
    QTest::addColumn<bool>("along");
    QTest::addColumn<double>("altitude");
    QTest::addColumn<double>("width");
    QTest::addColumn<double>("depth");
    QTest::addColumn<double>("spacing");
    QTest::addColumn<double>("speed");
    QTest::addColumn<bool>("terrain");
    QTest::addColumn<double>("height");
    QTest::addColumn<QString>("error");

    const double unknown = qQNaN();
    const QString odd =
        QStringLiteral("With lanes along the heading the width must be an odd number of lane spacings.");
    QTest::newRow("defaults") << false << 30.0 << 100.0 << 100.0 << 20.0 << 6.0 << false << unknown << QString();
    QTest::newRow("altitude 10") << false << 10.0 << 100.0 << 100.0 << 20.0 << 6.0 << false << unknown << QString();
    QTest::newRow("altitude 9.9") << false << 9.9 << 100.0 << 100.0 << 20.0 << 6.0 << false << unknown
                                  << QStringLiteral("Altitude must be at least 10 m");
    QTest::newRow("spacing over depth") << false << 30.0 << 100.0 << 50.0 << 80.0 << 6.0 << false << unknown
                                        << QStringLiteral("Lane spacing must not be more than the grid depth");
    QTest::newRow("speed over MPC_XY_VEL_MAX") << false << 30.0 << 100.0 << 100.0 << 20.0 << 12.5 << false << unknown
                                               << QStringLiteral("above the vehicle maximum of 12 m/s");
    QTest::newRow("no speed") << false << 30.0 << 100.0 << 100.0 << 20.0 << 0.0 << false << unknown
                              << QStringLiteral("Flight speed must be greater than 0.");
    // With terrain following the altitude rule applies to the height above ground, not the relative altitude
    QTest::newRow("terrain, height 10") << false << 5.0 << 100.0 << 100.0 << 20.0 << 6.0 << true << 10.0 << QString();
    QTest::newRow("terrain, height 9.9") << false << 5.0 << 100.0 << 100.0 << 20.0 << 6.0 << true << 9.9
                                         << QStringLiteral("Height above ground must be at least 10 m");
    QTest::newRow("terrain, height unknown") << false << 30.0 << 100.0 << 100.0 << 20.0 << 6.0 << true << unknown
                                             << QStringLiteral("The height above ground isn't known.");
    // Along the heading: 5 lanes would end at the far end
    QTest::newRow("along, 6 lanes") << true << 30.0 << 100.0 << 100.0 << 20.0 << 6.0 << false << unknown << QString();
    QTest::newRow("along, 5 lanes") << true << 30.0 << 80.0 << 100.0 << 20.0 << 6.0 << false << unknown << odd;
    QTest::newRow("along, not whole lanes") << true << 30.0 << 90.0 << 100.0 << 20.0 << 6.0 << false << unknown << odd;
    QTest::newRow("along, spacing over width") << true << 30.0 << 10.0 << 100.0 << 20.0 << 6.0 << false << unknown
                                               << QStringLiteral("Lane spacing must not be more than the grid width.");
}

void TagGridPathTest::_validation()
{
    QFETCH(bool, along);
    QFETCH(double, altitude);
    QFETCH(double, width);
    QFETCH(double, depth);
    QFETCH(double, spacing);
    QFETCH(double, speed);
    QFETCH(bool, terrain);
    QFETCH(double, height);
    QFETCH(QString, error);

    TagGridPath::Params params = pathTestParams(along);
    params.altitudeM = altitude;
    params.widthM = width;
    params.depthM = depth;
    params.spacingM = spacing;
    params.cruiseSpeedMS = speed;
    params.terrainFollow = terrain;
    params.heightAboveGroundM = height;

    const QString actual = TagGridPath::validate(params);
    if (error.isEmpty()) {
        QVERIFY2(actual.isEmpty(), qPrintable(actual));
        QCOMPARE(TagGridPath::flightAltitudeM(params), terrain ? height : altitude);
    } else {
        QVERIFY2(actual.contains(error), qPrintable(actual));
    }
}

void TagGridPathTest::_lanesOnRowsInFlownOrder_data()
{
    QTest::addColumn<bool>("along");
    QTest::addColumn<double>("heading");
    QTest::addColumn<int>("side");
    QTest::addColumn<double>("width");
    QTest::addColumn<double>("depth");
    QTest::addColumn<double>("spacing");
    QTest::addColumn<double>("turnaround");
    QTest::addColumn<bool>("alternate");

    struct Size
    {
        double width;
        double depth;
        double spacing;
    };

    const auto addRows = [](bool along, std::initializer_list<double> headings, std::initializer_list<Size> sizes) {
        for (const double heading : headings) {
            for (const int side : {int(TagGridPath::StartSide::Left), int(TagGridPath::StartSide::Right)}) {
                for (const bool alternate : {true, false}) {
                    for (const Size& size : sizes) {
                        QTest::addRow("%s %g %s %s W%g D%g s%g", along ? "along" : "across", heading,
                                      side ? "Right" : "Left", alternate ? "alternate" : "in order", size.width,
                                      size.depth, size.spacing)
                            << along << heading << side << size.width << size.depth << size.spacing << 15.0
                            << alternate;
                    }
                }
            }
        }
    };
    // Across: 6 lanes (the default), 5 (odd: the last lane ends on the far side), and the editor's smallest grid
    addRows(false, {0.0, 37.5, 142.0, 225.0, 300.0}, {{100.0, 100.0, 20.0}, {100.0, 80.0, 20.0}, {10.0, 10.0, 2.0}});
    // Along: 6 lanes, 4, the editor's smallest, and 8 with a lane length which isn't a multiple of the spacing
    addRows(true, {0.0, 142.0, 300.0},
            {{100.0, 100.0, 20.0}, {60.0, 60.0, 20.0}, {10.0, 10.0, 2.0}, {140.0, 85.0, 20.0}});
    // No turnaround: each lane is its two ends
    QTest::newRow("across, no turnaround")
        << false << 37.5 << int(TagGridPath::StartSide::Left) << 100.0 << 100.0 << 20.0 << 0.0 << true;
    QTest::newRow("along, no turnaround")
        << true << 37.5 << int(TagGridPath::StartSide::Right) << 100.0 << 100.0 << 20.0 << 0.0 << false;
}

void TagGridPathTest::_lanesOnRowsInFlownOrder()
{
    QFETCH(bool, along);
    QFETCH(double, heading);
    QFETCH(int, side);
    QFETCH(double, width);
    QFETCH(double, depth);
    QFETCH(double, spacing);
    QFETCH(double, turnaround);
    QFETCH(bool, alternate);

    TagGridPath::Params params = pathTestParams(along, heading, static_cast<TagGridPath::StartSide>(side));
    params.widthM = width;
    params.depthM = depth;
    params.spacingM = spacing;
    params.turnaroundM = turnaround;
    params.alternateTransects = alternate;
    QVERIFY2(TagGridPath::validate(params).isEmpty(), qPrintable(TagGridPath::validate(params)));

    const QList<TagGridPath::Lane> lanes = TagGridPath::flightLanes(params);
    const int count = qRound((along ? width : depth) / spacing) + 1;
    QCOMPARE(TagGridPath::laneCount(params), count);
    QCOMPARE(lanes.count(), count);

    const double sigma = pathTestSideSign(params);
    const QList<int> order = pathTestOrder(count, alternate);
    for (qsizetype flown = 0; flown < lanes.count(); flown++) {
        const QString where = QStringLiteral("lane flown %1 (k %2)").arg(flown).arg(order[flown]);
        const TagGridPath::Lane points = pathTestLanePoints(lanes[flown]);
        const bool hasTurnaround = turnaround > 0.0;
        QCOMPARE(points.count(), hasTurnaround ? 4 : 2);
        const TagGridPath::Point& start = points[hasTurnaround ? 1 : 0];
        const TagGridPath::Point& end = points[hasTurnaround ? 2 : 1];
        QCOMPARE(start.type, TagGridPath::PointType::LaneStart);
        QCOMPARE(end.type, TagGridPath::PointType::LaneEnd);

        // Lane k is k·s from the first, and each lane is flown the opposite way to the one before
        const double offset = order[flown] * spacing;
        const bool outward = (flown % 2) == 0;
        QPointF wantStart;
        QPointF wantEnd;
        QPointF wantBefore;
        QPointF wantAfter;
        if (along) {
            const double x = sigma * (width / 2.0 - offset);
            const QPointF near(x, turnaround);
            const QPointF far(x, turnaround + depth);
            wantStart = outward ? near : far;
            wantEnd = outward ? far : near;
            // The near turnarounds end on the origin's row
            wantBefore = QPointF(x, outward ? 0.0 : (depth + 2.0 * turnaround));
            wantAfter = QPointF(x, outward ? (depth + 2.0 * turnaround) : 0.0);
        } else {
            const double direction = outward ? sigma : -sigma;
            wantStart = QPointF(direction * width / 2.0, offset);
            wantEnd = QPointF(-direction * width / 2.0, offset);
            wantBefore = QPointF(direction * (width / 2.0 + turnaround), offset);
            wantAfter = QPointF(-direction * (width / 2.0 + turnaround), offset);
        }
        QVERIFY2(pathTestNear(pathTestCell(params, start.coordinate), wantStart.x(), wantStart.y(),
                              PATH_TEST_CELL_TOLERANCE_M),
                 qPrintable(where));
        QVERIFY2(
            pathTestNear(pathTestCell(params, end.coordinate), wantEnd.x(), wantEnd.y(), PATH_TEST_CELL_TOLERANCE_M),
            qPrintable(where));
        if (hasTurnaround) {
            QCOMPARE(points.first().type, TagGridPath::PointType::Turnaround);
            QCOMPARE(points.last().type, TagGridPath::PointType::Turnaround);
            QVERIFY2(pathTestNear(pathTestCell(params, points.first().coordinate), wantBefore.x(), wantBefore.y(),
                                  PATH_TEST_TURNAROUND_TOLERANCE_M),
                     qPrintable(where));
            QVERIFY2(pathTestNear(pathTestCell(params, points.last().coordinate), wantAfter.x(), wantAfter.y(),
                                  PATH_TEST_TURNAROUND_TOLERANCE_M),
                     qPrintable(where));
        }
    }

    // Around the lanes: across the heading a lead-in before the first and a lead-out after the last, along it
    // neither, and always the return waypoint at the origin last
    for (qsizetype flown = 0; flown < lanes.count(); flown++) {
        const qsizetype extra = lanes[flown].count() - pathTestLanePoints(lanes[flown]).count();
        const qsizetype expectedExtra =
            ((!along && (flown == 0)) ? 1 : 0) + ((flown == lanes.count() - 1) ? (along ? 1 : 2) : 0);
        QCOMPARE(extra, expectedExtra);
    }
    const TagGridPath::Lane& last = lanes.last();
    QCOMPARE(last.last().type, TagGridPath::PointType::Return);
    QCOMPARE(last.last().coordinate, QGeoCoordinate(params.origin.latitude(), params.origin.longitude()));
    if (along) {
        // An even lane count: the last lane ends at the near end, and nothing is behind the origin's row
        QVERIFY(std::abs(pathTestCell(params, last[last.count() - 2].coordinate).y()) <=
                PATH_TEST_TURNAROUND_TOLERANCE_M);
        for (const TagGridPath::Lane& lane : lanes) {
            for (const TagGridPath::Point& point : lane) {
                QVERIFY(pathTestCell(params, point.coordinate).y() >= -PATH_TEST_TURNAROUND_TOLERANCE_M);
            }
        }
    } else {
        QCOMPARE(lanes.first().first().type, TagGridPath::PointType::LeadIn);
        QCOMPARE(last[last.count() - 2].type, TagGridPath::PointType::LeadOut);
    }
}

void TagGridPathTest::_lanesOnRowsAtEveryHeading()
{
    // Every 15° of heading, with the settings' extremes: the deepest grid, the widest, the finest spacing, and a
    // square one. Every lane end exactly on its row: no lane is dropped, added or shifted at any heading.
    struct Size
    {
        double widthM;
        double depthM;
        double spacingM;
    };

    const Size sizes[] = {{20.0, 500.0, 20.0}, {500.0, 60.0, 20.0}, {10.0, 30.0, 2.0}, {100.0, 120.0, 20.0}};
    int grids = 0;
    for (double heading = 0.0; heading < 360.0; heading += 15.0) {
        for (const Size& size : sizes) {
            for (const bool along : {false, true}) {
                TagGridPath::Params params = pathTestParams(
                    along, heading, (grids % 2) ? TagGridPath::StartSide::Left : TagGridPath::StartSide::Right);
                params.widthM = size.widthM;
                params.depthM = size.depthM;
                params.spacingM = size.spacingM;
                params.alternateTransects = (grids % 3) != 0;
                grids++;
                const QString where = QStringLiteral("%1 ψ %2, %3 × %4 m, s %5")
                                          .arg(along ? QStringLiteral("along") : QStringLiteral("across"))
                                          .arg(heading)
                                          .arg(size.widthM)
                                          .arg(size.depthM)
                                          .arg(size.spacingM);
                QVERIFY2(TagGridPath::validate(params).isEmpty(), qPrintable(where));

                QList<double> rows;
                for (const TagGridPath::Lane& lane : TagGridPath::flightLanes(params)) {
                    for (const TagGridPath::Point& point : pathTestLanePoints(lane)) {
                        if (point.type != TagGridPath::PointType::Turnaround) {
                            const QPointF cell = pathTestCell(params, point.coordinate);
                            rows.append(along ? (cell.x() + size.widthM / 2.0) : cell.y());
                        }
                    }
                }
                std::sort(rows.begin(), rows.end());
                const int count = qRound((along ? size.widthM : size.depthM) / size.spacingM) + 1;
                QVERIFY2(rows.count() == 2 * count, qPrintable(where));
                for (qsizetype i = 0; i < rows.count(); i++) {
                    QVERIFY2(std::abs(rows[i] - (i / 2) * size.spacingM) <= PATH_TEST_CELL_TOLERANCE_M,
                             qPrintable(where + QStringLiteral(": lane %1 at %2").arg(i / 2).arg(rows[i])));
                }
            }
        }
    }
}

void TagGridPathTest::_leadInOutBetweenRows_data()
{
    QTest::addColumn<double>("heading");
    QTest::addColumn<int>("side");
    QTest::addColumn<bool>("alternate");
    QTest::addColumn<double>("depth");
    QTest::addColumn<double>("spacing");

    const auto addRow = [](double heading, TagGridPath::StartSide side, bool alternate, double depth, double spacing) {
        QTest::addRow("%g %s%s D%g s%g", heading, (side == TagGridPath::StartSide::Left) ? "Left" : "Right",
                      alternate ? " alternate" : "", depth, spacing)
            << heading << int(side) << alternate << depth << spacing;
    };
    // Unclamped: 10 m ahead of the first waypoint and 10 m back from the last
    addRow(37.5, TagGridPath::StartSide::Left, true, 100.0, 20.0);
    addRow(300.0, TagGridPath::StartSide::Right, false, 80.0, 20.0);
    // The editor's smallest grid: D 10 m, s 2 m, 6 lanes
    addRow(37.5, TagGridPath::StartSide::Right, true, 10.0, 2.0);
    addRow(37.5, TagGridPath::StartSide::Left, false, 10.0, 2.0);
    // Below the editor's minimum depth: the lead-in is clamped to the far row
    addRow(142.0, TagGridPath::StartSide::Left, true, 2.0, 2.0);
    addRow(300.0, TagGridPath::StartSide::Left, true, 4.0, 2.0);
    // s 2 and s 5 with alternate on: the lead-out is clamped to the start row (even and odd lane counts)
    addRow(37.5, TagGridPath::StartSide::Left, true, 20.0, 2.0);
    addRow(37.5, TagGridPath::StartSide::Right, true, 18.0, 2.0);
    addRow(225.0, TagGridPath::StartSide::Left, true, 100.0, 5.0);
}

void TagGridPathTest::_leadInOutBetweenRows()
{
    QFETCH(double, heading);
    QFETCH(int, side);
    QFETCH(bool, alternate);
    QFETCH(double, depth);
    QFETCH(double, spacing);

    TagGridPath::Params params = pathTestParams(false, heading, static_cast<TagGridPath::StartSide>(side));
    params.alternateTransects = alternate;
    params.depthM = depth;
    params.spacingM = spacing;
    const QList<TagGridPath::Lane> lanes = TagGridPath::flightLanes(params);
    QVERIFY(!lanes.isEmpty());

    const TagGridPath::Lane& firstLane = lanes.first();
    const TagGridPath::Lane& lastLane = lanes.last();
    QCOMPARE(firstLane.first().type, TagGridPath::PointType::LeadIn);
    QCOMPARE(lastLane[lastLane.count() - 2].type, TagGridPath::PointType::LeadOut);
    const QPointF leadIn = pathTestCell(params, firstLane.first().coordinate);
    const QPointF first = pathTestCell(params, firstLane[1].coordinate);
    const QPointF leadOut = pathTestCell(params, lastLane[lastLane.count() - 2].coordinate);
    const QPointF last = pathTestCell(params, lastLane[lastLane.count() - 3].coordinate);

    // Straight ahead of the first waypoint and straight back from the last, never behind the start row (y = 0) or
    // beyond the far row (y = D)
    QVERIFY2(pathTestNear(leadIn, first.x(), std::min(first.y() + TagGridPath::LEAD_IN_AHEAD_M, depth),
                          PATH_TEST_CELL_TOLERANCE_M),
             qPrintable(QStringLiteral("%1, %2").arg(leadIn.x()).arg(leadIn.y())));
    QVERIFY2(pathTestNear(leadOut, last.x(), std::max(last.y() - TagGridPath::LEAD_OUT_BACK_M, 0.0),
                          PATH_TEST_CELL_TOLERANCE_M),
             qPrintable(QStringLiteral("%1, %2").arg(leadOut.x()).arg(leadOut.y())));
    for (const QPointF& cell : {leadIn, leadOut}) {
        QVERIFY((cell.y() >= -PATH_TEST_CELL_TOLERANCE_M) && (cell.y() <= depth + PATH_TEST_CELL_TOLERANCE_M));
    }
}

void TagGridPathTest::_invalidGridHasNoLanes()
{
    TagGridPath::Params noSpacing = pathTestParams(false);
    noSpacing.spacingM = 0.0;
    QVERIFY(TagGridPath::flightLanes(noSpacing).isEmpty());
    QCOMPARE(TagGridPath::laneCount(noSpacing), 0);

    TagGridPath::Params noOrigin = pathTestParams(true);
    noOrigin.origin = QGeoCoordinate();
    QVERIFY(TagGridPath::flightLanes(noOrigin).isEmpty());
}

void TagGridPathTest::_estimatedTime()
{
    // Two 100 m legs at 5 m/s, and a fixed time for each of the two waypoints after the start
    const QGeoCoordinate a(47.0, 8.0);
    const QGeoCoordinate b = a.atDistanceAndAzimuth(100.0, 90.0);
    const QGeoCoordinate c = b.atDistanceAndAzimuth(100.0, 0.0);
    QCOMPARE(TagGridPath::TIME_PER_WAYPOINT_S, 1.2);
    QVERIFY(std::abs(TagGridPath::estimatedTimeS({a, b, c}, 5.0, 2) - (40.0 + 2.4)) < 1e-6);
}

UT_REGISTER_TEST(TagGridPathTest, TestLabel::Unit)
