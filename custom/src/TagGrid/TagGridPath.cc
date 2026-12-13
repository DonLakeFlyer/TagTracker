#include "TagGridPath.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <QtCore/QCoreApplication>
#include <QtCore/QtMath>

#include "QGCGeo.h"

namespace {

QString tagGridPathTr(const char* text)
{
    return QCoreApplication::translate("TagGridPath", text);
}

}  // namespace

namespace TagGridPath {

double flightAltitudeM(const Params& params)
{
    return params.terrainFollow ? params.heightAboveGroundM : params.altitudeM;
}

QString validate(const Params& params)
{
    const double numbers[] = {params.headingDeg, params.altitudeM,     params.widthM,     params.depthM,
                              params.spacingM,   params.cruiseSpeedMS, params.turnaroundM};
    for (const double value : numbers) {
        if (!std::isfinite(value)) {
            return tagGridPathTr("Grid parameters must be finite numbers.");
        }
    }
    if (!params.origin.isValid()) {
        return tagGridPathTr("The grid origin is not a valid position.");
    }
    if ((params.headingDeg < 0.0) || (params.headingDeg >= 360.0)) {
        return tagGridPathTr("Heading must be from 0 up to 360 degrees.");
    }
    if (params.terrainFollow) {
        if (!std::isfinite(params.heightAboveGroundM)) {
            return tagGridPathTr("The height above ground isn't known.");
        }
        if (params.heightAboveGroundM < MIN_GRID_ALTITUDE_M) {
            return tagGridPathTr("Height above ground must be at least %1 m to start a grid.").arg(MIN_GRID_ALTITUDE_M);
        }
    } else if (params.altitudeM < MIN_GRID_ALTITUDE_M) {
        return tagGridPathTr("Altitude must be at least %1 m to start a grid.").arg(MIN_GRID_ALTITUDE_M);
    }
    if ((params.widthM <= 0.0) || (params.depthM <= 0.0) || (params.spacingM <= 0.0)) {
        return tagGridPathTr("Grid width, depth and lane spacing must be greater than 0.");
    }
    if (lanesAlong(params)) {
        if (params.spacingM > params.widthM) {
            return tagGridPathTr("Lane spacing must not be more than the grid width.");
        }
        // An even lane count ends the survey at the near end, on the tap row
        const double gaps = params.widthM / params.spacingM;
        if ((std::abs(gaps - std::round(gaps)) > 1e-9) || ((qRound(gaps) % 2) == 0)) {
            return tagGridPathTr("With lanes along the heading the width must be an odd number of lane spacings.");
        }
    } else if (params.spacingM > params.depthM) {
        return tagGridPathTr("Lane spacing must not be more than the grid depth.");
    }
    if (params.turnaroundM < 0.0) {
        return tagGridPathTr("Turnaround distance must not be negative.");
    }
    if (params.cruiseSpeedMS <= 0.0) {
        return tagGridPathTr("Flight speed must be greater than 0.");
    }
    if (std::isfinite(params.maxSpeedMS) && (params.cruiseSpeedMS > params.maxSpeedMS)) {
        return tagGridPathTr("Flight speed %1 m/s is above the vehicle maximum of %2 m/s.")
            .arg(params.cruiseSpeedMS)
            .arg(params.maxSpeedMS);
    }
    return QString();
}

QGeoCoordinate cellToCoordinate(const QGeoCoordinate& origin, double headingDeg, double x, double y)
{
    const double psi = qDegreesToRadians(headingDeg);
    const double north = y * std::cos(psi) - x * std::sin(psi);
    const double east = y * std::sin(psi) + x * std::cos(psi);
    QGeoCoordinate coordinate;
    QGCGeo::convertNedToGeo(north, east, 0.0, QGeoCoordinate(origin.latitude(), origin.longitude()), coordinate);
    // Latitude and longitude only, as for any polygon vertex QGC makes
    return QGeoCoordinate(coordinate.latitude(), coordinate.longitude());
}

QPointF coordinateToCell(const QGeoCoordinate& origin, double headingDeg, const QGeoCoordinate& coordinate)
{
    double north = 0.0;
    double east = 0.0;
    double down = 0.0;
    QGCGeo::convertGeoToNed(QGeoCoordinate(coordinate.latitude(), coordinate.longitude()),
                            QGeoCoordinate(origin.latitude(), origin.longitude()), north, east, down);
    const double psi = qDegreesToRadians(headingDeg);
    return QPointF(-north * std::sin(psi) + east * std::cos(psi), north * std::cos(psi) + east * std::sin(psi));
}

double laneSpanM(const Params& params)
{
    return lanesAlong(params) ? params.widthM : params.depthM;
}

int laneCount(const Params& params)
{
    return (params.spacingM > 0.0) ? (qRound(laneSpanM(params) / params.spacingM) + 1) : 0;
}

QList<QGeoCoordinate> cellPolygon(const Params& params)
{
    const auto corner = [&params](double x, double y) {
        return cellToCoordinate(params.origin, params.headingDeg, x, y);
    };
    if (lanesAlong(params)) {
        const double halfWidth = params.widthM / 2.0 + params.spacingM / 2.0;
        const double near = params.turnaroundM;
        const double far = params.turnaroundM + params.depthM;
        return {corner(halfWidth, near), corner(halfWidth, far), corner(-halfWidth, far), corner(-halfWidth, near)};
    }
    const double halfWidth = params.widthM / 2.0;
    const double front = -params.spacingM / 2.0;
    const double back = params.depthM + params.spacingM / 2.0;
    return {corner(-halfWidth, front), corner(halfWidth, front), corner(halfWidth, back), corner(-halfWidth, back)};
}

QGeoCoordinate leadInCoordinate(const Params& params, const QGeoCoordinate& firstWaypoint)
{
    const QPointF first = coordinateToCell(params.origin, params.headingDeg, firstWaypoint);
    return cellToCoordinate(params.origin, params.headingDeg, first.x(),
                            std::min(first.y() + LEAD_IN_AHEAD_M, params.depthM));
}

QGeoCoordinate leadOutCoordinate(const Params& params, const QGeoCoordinate& lastWaypoint)
{
    const QPointF last = coordinateToCell(params.origin, params.headingDeg, lastWaypoint);
    return cellToCoordinate(params.origin, params.headingDeg, last.x(), std::max(last.y() - LEAD_OUT_BACK_M, 0.0));
}

QList<Lane> flightLanes(const Params& params)
{
    if (!validate(params).isEmpty()) {
        return {};
    }

    const auto cell = [&params](double x, double y) {
        return cellToCoordinate(params.origin, params.headingDeg, x, y);
    };
    const bool along = lanesAlong(params);
    const double sigma = (params.startSide == StartSide::Left) ? -1.0 : 1.0;
    const int count = laneCount(params);

    QList<int> order;
    if (params.alternateTransects) {
        for (int k = 0; k < count; k += 2) {
            order.append(k);
        }
        for (int k = count - 1; k > 0; k--) {
            if (k % 2) {
                order.append(k);
            }
        }
    } else {
        for (int k = 0; k < count; k++) {
            order.append(k);
        }
    }

    QList<Lane> lanes;
    for (qsizetype flown = 0; flown < order.count(); flown++) {
        const double offset = order[flown] * params.spacingM;
        QGeoCoordinate start;
        QGeoCoordinate end;
        if (along) {
            const double x = sigma * (params.widthM / 2.0 - offset);
            start = cell(x, params.turnaroundM);
            end = cell(x, params.turnaroundM + params.depthM);
        } else {
            start = cell(sigma * params.widthM / 2.0, offset);
            end = cell(-sigma * params.widthM / 2.0, offset);
        }
        if (flown % 2) {
            std::swap(start, end);
        }

        Lane lane;
        if (params.turnaroundM > 0.0) {
            // QGeoCoordinate's sphere, as QGC's Survey extends its lanes, so the path is the one flown before
            lane.append({start.atDistanceAndAzimuth(-params.turnaroundM, start.azimuthTo(end)), PointType::Turnaround});
        }
        lane.append({start, PointType::LaneStart});
        lane.append({end, PointType::LaneEnd});
        if (params.turnaroundM > 0.0) {
            lane.append({end.atDistanceAndAzimuth(-params.turnaroundM, end.azimuthTo(start)), PointType::Turnaround});
        }
        lanes.append(lane);
    }
    if (lanes.isEmpty()) {
        return lanes;
    }

    if (!along) {
        // Ahead of the first waypoint, so that the vehicle turns onto the start row instead of stopping and reversing
        // on it, and off the last row the way it came onto the first
        lanes.first().prepend({leadInCoordinate(params, lanes.first().first().coordinate), PointType::LeadIn});
        lanes.last().append({leadOutCoordinate(params, lanes.last().last().coordinate), PointType::LeadOut});
    }
    // Back to the origin, where the mission ends hovering
    lanes.last().append({QGeoCoordinate(params.origin.latitude(), params.origin.longitude()), PointType::Return});
    return lanes;
}

double estimatedTimeS(const QList<QGeoCoordinate>& path, double cruiseSpeedMS, int waypointCount)
{
    double length = 0.0;
    for (qsizetype i = 1; i < path.count(); i++) {
        length += path[i - 1].distanceTo(path[i]);
    }
    return length / cruiseSpeedMS + waypointCount * TIME_PER_WAYPOINT_S;
}

void snapLaneSpan(Params& params, const SpanLimits& limits)
{
    // Lane count tolerance, so 100 / 20 is never 4.999…
    constexpr double laneEps = 1e-9;

    if (params.spacingM <= 0.0) {
        return;
    }
    if (lanesAlong(params)) {
        // An odd number of spacings is an even lane count
        double minGaps = std::max(1.0, std::ceil(limits.widthMin / params.spacingM - laneEps));
        if (std::fmod(minGaps, 2.0) == 0.0) {
            minGaps += 1.0;
        }
        double maxGaps = std::max(1.0, std::floor(limits.widthMax / params.spacingM + laneEps));
        if (std::fmod(maxGaps, 2.0) == 0.0) {
            maxGaps -= 1.0;
        }
        const double gaps = 2.0 * std::round((params.widthM / params.spacingM - 1.0) / 2.0) + 1.0;
        params.widthM = std::clamp(gaps, minGaps, std::max(minGaps, maxGaps)) * params.spacingM;
        return;
    }
    const double minLanes = std::max(1.0, std::ceil(limits.depthMin / params.spacingM - laneEps));
    const double maxLanes = std::max(1.0, std::floor(limits.depthMax / params.spacingM + laneEps));
    const double lanes = std::round(params.depthM / params.spacingM);
    params.depthM = std::clamp(lanes, minLanes, std::max(minLanes, maxLanes)) * params.spacingM;
}

}  // namespace TagGridPath
