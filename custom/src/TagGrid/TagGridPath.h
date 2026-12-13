#pragma once

#include <limits>

#include <QtCore/QList>
#include <QtCore/QPointF>
#include <QtCore/QString>
#include <QtPositioning/QGeoCoordinate>

/// The tag grid's geometry, worked out from the vehicle pose it was created from and the grid's values alone: parallel
/// lanes ahead of the vehicle, then one waypoint back at the point the grid was created from. Lanes across the heading
/// also get a lead-in waypoint before the first lane and a lead-out waypoint after the last. No arcs and no RTL.
/// Pure functions: no plan and no vehicle.
namespace TagGridPath {

/// Lowest altitude a grid may be flown at (relative, or above terrain with terrain following)
constexpr double MIN_GRID_ALTITUDE_M = 10.0;
/// Longest grid: the leg out to the lanes, the lanes, and the leg back to the origin
constexpr double MAX_GRID_TIME_S = 20.0 * 60.0;
/// The time estimate adds this for each waypoint flown, for the corners and speed-ups the path length / speed leaves
/// out. Path length / speed alone was 13-16 % low in every default grid flown in SITL from 2026-12-03 to 12-07 (6 m/s,
/// MPC_ACC_HOR 1.5, NAV_ACC_RAD 5): along the heading 173 s for 198-204 s flown (25 waypoints), across it 185 s for
/// 213-219 s (27 waypoints). 1.1 s fits both on average; this rounds up, so the estimate errs towards the slowest
/// flights (203 s and 217 s), as it also sets the 20 minute limit.
constexpr double TIME_PER_WAYPOINT_S = 1.2;
/// Across the heading only: the lead-in waypoint is this far ahead of the first waypoint of the first lane (its
/// turnaround), along +ψ, so that it stays in the area ahead of the origin, but never beyond the far row (y = D). The
/// vehicle then turns onto the start row in two gentle turns instead of stopping and reversing there (SITL: 5 m merges
/// the turns, 15 m and 25 m gain nothing). Relies on the vehicle's NAV_ACC_RAD of 5 m.
constexpr double LEAD_IN_AHEAD_M = 10.0;
/// Across the heading only: the lead-out waypoint is this far back from the last waypoint of the last lane (its
/// turnaround), along −ψ (toward the start row), so that the leg back turns off the last row the way the leg out turned
/// onto the first, but never behind the start row (y = 0)
constexpr double LEAD_OUT_BACK_M = 10.0;

enum class StartSide
{
    Left,
    Right,
};

/// The lanes' direction relative to the heading ψ at creation
enum class LaneDirection
{
    /// Lanes along ψ, from the origin's row forward: x ∈ [−W/2, W/2] (lanes every s, W/s + 1 of them, an even count),
    /// lane length D, the near turnarounds on the origin's row (y = 0). No lead-in or lead-out.
    Along,
    /// Lanes across ψ: y ∈ [0, D] (rows every s, D/s + 1 of them), lane length W centred on the origin, with a
    /// lead-in and a lead-out
    Across,
};

/// The vehicle pose the grid was created from plus the grid's values. Defaults are the settings' defaults.
struct Params
{
    QGeoCoordinate origin;           ///< Vehicle position when the grid was created
    double headingDeg = 0.0;         ///< ψ, degrees true, [0, 360)
    double altitudeM = 0.0;          ///< h: relative altitude at creation, flown without terrain following
    LaneDirection laneDirection = LaneDirection::Along;
    double widthM = 100.0;           ///< W, centred on the origin (Along: the lanes span it)
    double depthM = 100.0;           ///< D, forward of the origin (Along: the lane length)
    double spacingM = 20.0;          ///< s, between lanes
    double cruiseSpeedMS = 6.0;      ///< The mission start flight speed
    StartSide startSide = StartSide::Left;
    double turnaroundM = 15.0;       ///< Each lane is extended by this at both ends
    bool alternateTransects = true;  ///< Out on every other lane, back on the ones in between
    bool terrainFollow = false;      ///< Altitudes calculated above terrain
    /// Flown with terrain following: the height above terrain of every waypoint
    double heightAboveGroundM = std::numeric_limits<double>::quiet_NaN();
    double maxSpeedMS = std::numeric_limits<double>::quiet_NaN();  ///< MPC_XY_VEL_MAX, NaN = unknown (no check)
    /// The vehicle's altitude above mean sea level at creation, NaN = unknown. With the terrain height at the origin it
    /// gives the vehicle's real height above the ground there.
    double altitudeAmslM = std::numeric_limits<double>::quiet_NaN();
};

enum class PointType
{
    LeadIn,
    Turnaround,
    LaneStart,
    LaneEnd,
    LeadOut,
    Return,
};

struct Point
{
    QGeoCoordinate coordinate;
    PointType type;
};

/// One lane's waypoints in the order flown: [turnaround,] start, end[, turnaround]
using Lane = QList<Point>;

/// The grid's altitude: heightAboveGroundM with terrain following, otherwise the relative altitude.
[[nodiscard]] double flightAltitudeM(const Params& params);

/// Empty string when the grid can be laid out, otherwise a user-facing reason.
[[nodiscard]] QString validate(const Params& params);

/// Cell frame (+x right, +y forward of headingDeg, ground metres) to lat/lon. The frame is QGC's WGS84 local tangent
/// plane at the origin (QGCGeo). (QGeoCoordinate's sphere is ~0.3% short east-west: 1.5 m over a 500 m grid.)
[[nodiscard]] QGeoCoordinate cellToCoordinate(const QGeoCoordinate& origin, double headingDeg, double x, double y);

/// Lat/lon to the cell frame: x right, y forward of headingDeg.
[[nodiscard]] QPointF coordinateToCell(const QGeoCoordinate& origin, double headingDeg,
                                       const QGeoCoordinate& coordinate);

/// Lanes along the heading?
[[nodiscard]] inline bool lanesAlong(const Params& params)
{
    return params.laneDirection == LaneDirection::Along;
}

/// The lanes' span across them: D across the heading, W along it. Lane k is k·s from the first.
[[nodiscard]] double laneSpanM(const Params& params);

/// laneSpanM()/s + 1, to the nearest whole lane. 0 for a spacing which isn't positive.
[[nodiscard]] int laneCount(const Params& params);

/// The area the lanes cover, half a spacing beyond the outer lanes. Across the heading: x in [−W/2, W/2], y in
/// [−s/2, D + s/2]. Along it: x in [−W/2 − s/2, W/2 + s/2], y in [t, t + D], so that the near turnarounds (t long)
/// end on the origin's row. The first edge (vertex 0 to 1) runs along the lanes.
[[nodiscard]] QList<QGeoCoordinate> cellPolygon(const Params& params);

/// The lead-in waypoint: LEAD_IN_AHEAD_M ahead of the first lane's first waypoint along +ψ, in the cell frame, at
/// most at the far row: y = min(y_first + LEAD_IN_AHEAD_M, D). The editor's depth is whole lanes, so D is the far row.
[[nodiscard]] QGeoCoordinate leadInCoordinate(const Params& params, const QGeoCoordinate& firstWaypoint);

/// The lead-out waypoint: LEAD_OUT_BACK_M back from the last lane's last waypoint along −ψ, in the cell frame, at
/// least at the start row: y = max(y_last − LEAD_OUT_BACK_M, 0).
[[nodiscard]] QGeoCoordinate leadOutCoordinate(const Params& params, const QGeoCoordinate& lastWaypoint);

/// Every waypoint flown after the origin, lane by lane in the order flown. Lane k is k·s from the first: across the
/// heading on y = k·s from x = σW/2 (σ: −1 left, +1 right), along it on x = σ(W/2 − k·s) from y = t. The lanes are
/// flown in order, or with alternateTransects out on 0, 2, 4… and back on …, 3, 1, each in the opposite direction to
/// the one before, the first from the start side (across) or the near end (along). Across the heading the first lane
/// begins with the lead-in and the last ends with the lead-out. The last lane always ends with the return waypoint at
/// the origin. Empty unless validate() passes.
[[nodiscard]] QList<Lane> flightLanes(const Params& params);

/// Horizontal length of the path / cruise speed, plus TIME_PER_WAYPOINT_S for each waypoint flown
[[nodiscard]] double estimatedTimeS(const QList<QGeoCoordinate>& path, double cruiseSpeedMS, int waypointCount);

/// The settings' ranges for the cell's width and depth
struct SpanLimits
{
    double widthMin = 0.0;
    double widthMax = 0.0;
    double depthMin = 0.0;
    double depthMax = 0.0;
};

/// Makes the lanes' span a whole number of lanes, within the limits: along the heading the width becomes the nearest
/// odd number of lane spacings (an even lane count, so the last lane ends on the near side), across it the depth
/// becomes the nearest whole number of them.
void snapLaneSpan(Params& params, const SpanLimits& limits);

}  // namespace TagGridPath
