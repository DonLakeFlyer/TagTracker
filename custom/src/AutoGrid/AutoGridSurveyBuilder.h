#pragma once

#include <limits>

#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QPointF>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QTimer>
#include <QtCore/QVariantList>
#include <QtPositioning/QGeoCoordinate>

class MissionItem;
class PlanMasterController;
class SimpleMissionItem;
class SurveyComplexItem;
class VisualMissionItem;

/// Auto Grid version 2 (docs/AUTO_GRID_SPEC.md §14): the pattern is QGC's own Survey, set only through Survey's
/// options, then one waypoint back at the Grid tap point. Lanes across the heading also get a lead-in waypoint before
/// the survey and a lead-out waypoint after it. No arcs, no per-waypoint edits and no RTL.
namespace AutoGridSurvey {

/// Lowest altitude a grid may be flown at (relative, or above terrain with terrain following)
constexpr double MIN_GRID_ALTITUDE_M = 10.0;
/// Longest grid: the leg out to the survey, the survey, and the leg back to the origin
constexpr double MAX_GRID_TIME_S = 20.0 * 60.0;
/// Lane k must lie within this of its row: y = k·s across the heading, x = −W/2 + k·s along it (checked on every
/// build)
constexpr double LANE_ROW_TOLERANCE_M = 1.0;
/// Survey drops or adds a lane that lies on a polygon edge. Closer than this, the polygon is widened (below).
constexpr double LANE_EDGE_MARGIN_MIN_M = 0.001;
/// Lengthening the polygon along the lanes moves Survey's lanes relative to its edges beside them (a longer
/// bounding-box diagonal) without moving those edges: by 0.75 × ∂diagonal/∂length × this, at least 5 mm within the
/// settings' sizes
constexpr double LANE_EDGE_WIDTH_NUDGE_M = 0.5;
/// Across the heading only: the lead-in waypoint is this far ahead of Survey's first waypoint (its first turnaround),
/// along +ψ, so that it stays in the area ahead of the tap point, but never beyond the far row (y = D). The vehicle
/// then turns onto the start row in two gentle turns instead of stopping and reversing there (T6 SITL: 5 m merges the
/// turns, 15 m and 25 m gain nothing). Relies on the vehicle's NAV_ACC_RAD of 5 m (spec §14).
constexpr double LEAD_IN_AHEAD_M = 10.0;
/// Across the heading only: the lead-out waypoint is this far back from Survey's last waypoint (its last turnaround),
/// along −ψ (toward the start row), so that the leg back turns off the last row the way the leg out turned onto the
/// first, but never behind the start row (y = 0)
constexpr double LEAD_OUT_BACK_M = 10.0;

enum class StartSide
{
    Left,
    Right,
};

/// The lanes' direction relative to the heading ψ at the tap
enum class LaneDirection
{
    /// Lanes along ψ, from the tap row forward: x ∈ [−W/2, W/2] (lanes every s, W/s + 1 of them, an even count), lane
    /// length D, the near turnarounds on the tap row (y = 0). No lead-in or lead-out.
    Along,
    /// Lanes across ψ: y ∈ [0, D] (rows every s, D/s + 1 of them), lane length W centred on the tap point, with a
    /// lead-in and a lead-out (Changes 5 to 8)
    Across,
};

/// The pose latched at the Grid tap plus the grid's values. Defaults are the settings' defaults.
struct Params
{
    QGeoCoordinate origin;           ///< Vehicle position at the Grid tap
    double headingDeg = 0.0;         ///< ψ, degrees true, [0, 360)
    double altitudeM = 0.0;          ///< h: relative altitude at the tap, flown without terrain following
    LaneDirection laneDirection = LaneDirection::Along;
    double widthM = 100.0;           ///< W, centred on the origin (Along: the lanes span it)
    double depthM = 100.0;           ///< D, forward of the origin (Along: the lane length)
    double spacingM = 20.0;          ///< s, Survey's transect spacing
    double cruiseSpeedMS = 6.0;      ///< The mission start flight speed
    StartSide startSide = StartSide::Left;
    double turnaroundM = 15.0;       ///< Survey's turnaround distance
    bool alternateTransects = true;  ///< Survey's "fly alternate transects"
    bool terrainFollow = false;      ///< Survey's terrain-calculated altitude mode
    /// Flown with terrain following: Survey's distance to surface and the return waypoint's height above terrain
    double heightAboveGroundM = std::numeric_limits<double>::quiet_NaN();
    double altitudeAmslM = std::numeric_limits<double>::quiet_NaN();  ///< Vehicle AMSL altitude at the tap
    double maxSpeedMS = std::numeric_limits<double>::quiet_NaN();     ///< MPC_XY_VEL_MAX, NaN = unknown (no check)
};

/// The grid's altitude: heightAboveGroundM with terrain following, otherwise the relative altitude.
[[nodiscard]] double flightAltitudeM(const Params& params);

/// Checks that don't need the survey built. Empty string when valid, otherwise a user-facing reason.
[[nodiscard]] QString validate(const Params& params);

/// Cell frame (+x right, +y forward of headingDeg, ground metres) to lat/lon. The frame is QGC's WGS84 local tangent
/// plane at the origin (QGCGeo), the same maths Survey lays its lanes out in, so a polygon made here and Survey's lane
/// spacing use one metric. (QGeoCoordinate's sphere is ~0.3% short east-west: 1.5 m over a 500 m grid.)
[[nodiscard]] QGeoCoordinate cellToCoordinate(const QGeoCoordinate& origin, double headingDeg, double x, double y);

/// Lat/lon to the cell frame: x right, y forward of headingDeg.
[[nodiscard]] QPointF coordinateToCell(const QGeoCoordinate& origin, double headingDeg,
                                       const QGeoCoordinate& coordinate);

/// Lanes along the heading?
[[nodiscard]] inline bool lanesAlong(const Params& params)
{
    return params.laneDirection == LaneDirection::Along;
}

/// The lanes' span across them: D across the heading, W along it. Lane k is k·s from its start.
[[nodiscard]] double laneSpanM(const Params& params);

/// A cell-frame point's offset across the lanes, from lane 0's row: y across the heading, x + W/2 along it
[[nodiscard]] double crossLaneOffsetM(const Params& params, const QPointF& cell);

/// The survey polygon. Across the heading: x in [−(W + extraWidthM)/2, (W + extraWidthM)/2], y in
/// [−s/2 + laneShiftM, D + s/2 + laneShiftM]. Along it: x in [−W/2 − s/2 + laneShiftM, W/2 + s/2 + laneShiftM],
/// y in [t, t + D + extraWidthM], so that the near turnarounds (t long) end on the tap row. The first edge (vertex 0 to
/// 1) runs along the lanes. Unshifted, it gives laneSpanM()/s + 1 lanes, each within s/2 of its row. The builder
/// chooses laneShiftM so that they're on their rows, and extraWidthM (0, or LANE_EDGE_WIDTH_NUDGE_M, along the lanes)
/// so that none lies on an edge (AutoGridSurveyBuilder).
[[nodiscard]] QList<QGeoCoordinate> cellPolygon(const Params& params, double laneShiftM = 0.0,
                                                double extraWidthM = 0.0);

/// The lead-in waypoint: LEAD_IN_AHEAD_M ahead of Survey's first waypoint along +ψ, in the cell frame's local plane,
/// at most at the far row: y = min(y_first + LEAD_IN_AHEAD_M, D). The card's depth is whole lanes, so D is the far row.
[[nodiscard]] QGeoCoordinate leadInCoordinate(const Params& params, const QGeoCoordinate& surveyFirstWaypoint);

/// The lead-out waypoint: LEAD_OUT_BACK_M back from Survey's last waypoint along −ψ, in the cell frame's local plane,
/// at least at the start row: y = max(y_last − LEAD_OUT_BACK_M, 0).
[[nodiscard]] QGeoCoordinate leadOutCoordinate(const Params& params, const QGeoCoordinate& surveyLastWaypoint);

/// Survey grid angle for lanes across the heading: ψ + 90, normalised to [0, 360).
[[nodiscard]] double gridAngleDeg(double headingDeg);

/// The grid angle Survey is given: the bearing of the polygon's first edge (vertex 0 to 1, along the lanes) in Survey's
/// own local plane at its first vertex, in [0, 360). That's gridAngleDeg(ψ) across the heading, or ψ along it, within
/// ~0.1°: the cell frame's sphere and Survey's WGS84 plane differ by ~0.3% east-west, which skews the rectangle
/// slightly. Lanes along this bearing are exactly parallel to the polygon's edges beside them, so none is clipped at a
/// corner.
[[nodiscard]] double surveyGridAngleDeg(const QList<QGeoCoordinate>& polygon);

/// Confirm text, e.g. "100×100 m, 20 m lanes, ~3.0 min, alt 30 m" ("alt 30 m above terrain" with terrain following).
[[nodiscard]] QString summaryLine(const Params& params, double estimatedTimeS);

}  // namespace AutoGridSurvey

/// Builds one Auto Grid as a QGC plan, in memory, never shown: an offline PlanMasterController (Plan-view mode, not
/// attached to any vehicle) with the mission start flight speed, a SurveyComplexItem added the way the Plan view adds
/// it, and a NAV_WAYPOINT back at the origin after it. Across the heading, a NAV_WAYPOINT lead-in (leadInCoordinate)
/// comes before the survey and a NAV_WAYPOINT lead-out (leadOutCoordinate) before the return waypoint. The planned
/// home altitude is the vehicle's home AMSL (latched AMSL − relative altitude) without terrain following, so that
/// QGC's terrain profile draws relative altitudes where they're flown. Building is
/// synchronous for a relative altitude. With terrain following, QGC's terrain queries are asynchronous: the builder is
/// Ready once the plan reports ReadyForSave, and Failed if that takes longer than the terrain timeout or a terrain
/// query fails. Nothing is sent to any vehicle.
class AutoGridSurveyBuilder : public QObject
{
    Q_OBJECT

public:
    enum class State
    {
        Building,  ///< Waiting for QGC's terrain data
        Ready,     ///< planItems() can be uploaded
        Failed,    ///< error() says why
    };

    /// Longest wait for the terrain heights of a terrain-following grid
    static constexpr int kTerrainTimeoutMsecs = 10000;

    explicit AutoGridSurveyBuilder(const AutoGridSurvey::Params& params, QObject* parent = nullptr,
                                   int terrainTimeoutMsecs = kTerrainTimeoutMsecs);
    ~AutoGridSurveyBuilder() override;

    State state() const { return _state; }

    bool ready() const { return _state == State::Ready; }

    QString error() const { return _error; }

    const AutoGridSurvey::Params& params() const { return _params; }

    /// The flight path as QGC draws it: origin → lead-in → Survey's visual transect points (turnarounds included) →
    /// lead-out → origin, without the lead-in and lead-out along the heading.
    /// Available once the survey is built, also while waiting for terrain. Empty if the build failed early.
    QVariantList flightPath() const { return _flightPath; }

    /// Survey's transect count
    int laneCount() const { return _laneCount; }

    /// The polygon given to Survey: cellPolygon() shifted by laneShiftM(). Empty if the build failed before it.
    QList<QGeoCoordinate> polygon() const { return _polygon; }

    /// How far the polygon was moved across the lanes (y across the heading, x along it) to put Survey's lanes on
    /// their rows, within ±s/2
    double laneShiftM() const { return _laneShiftM; }

    /// 0, or LANE_EDGE_WIDTH_NUDGE_M when a lane would otherwise have been on a polygon edge beside it (the polygon
    /// is then that much longer along the lanes)
    double extraWidthM() const { return _extraWidthM; }

    /// Survey's lanes, each as the mean crossLaneOffsetM() of its points, sorted from lane 0's row
    QList<double> laneRows() const;

    /// Horizontal length of flightPath() (the lead-in and lead-out legs included) / cruise speed, plus Survey's own
    /// additional time delay
    double estimatedTimeS() const { return _estimatedTimeS; }

    QString summary() const;

    PlanMasterController* planMasterController() const { return _planMasterController; }

    SurveyComplexItem* survey() const;

    /// The first waypoint flown, before Survey's items. Null along the heading.
    SimpleMissionItem* leadInItem() const;

    /// The waypoint after Survey's items, before the return waypoint. Null along the heading.
    SimpleMissionItem* leadOutItem() const;

    SimpleMissionItem* returnItem() const;

    /// The mission as QGC sends a plan (MissionController's conversion): the planned home item at index 0, which
    /// PlanManager drops for PX4, then the mission start items, the lead-in waypoint (across the heading), Survey's
    /// items, the lead-out waypoint (across the heading) and the return waypoint. The caller owns the items. Empty
    /// unless ready().
    QList<MissionItem*> planItems(QObject* missionItemParent = nullptr) const;

    /// Wire seq of the last item (the return waypoint) for a planItems() list: PX4 drops the home item.
    static int finalWireSeq(const QList<MissionItem*>& planItems) { return static_cast<int>(planItems.count()) - 2; }

signals:
    void stateChanged();

private:
    void _build();
    void _chooseEntryLocation();
    /// Moves the polygon so that Survey's lane nearest lane 0's row runs through it, then checks every lane's row
    bool _placeLanesOnRows();
    /// Offset of Survey's lane nearest lane 0's row, NaN with no lanes
    double _nearestLaneRow() const;
    /// The lead-in (across the heading), the survey, the lead-out (across the heading) and the return waypoint
    QList<VisualMissionItem*> _missionItems() const;
    /// A NAV_WAYPOINT at the survey's altitude, inserted at visualItemIndex (−1 appends). nullptr if QGC can't make it.
    SimpleMissionItem* _insertWaypoint(const QGeoCoordinate& coordinate, int visualItemIndex);
    void _checkReady();
    void _setState(State state, const QString& error = QString());

    AutoGridSurvey::Params _params;
    State _state = State::Building;
    QString _error;
    PlanMasterController* _planMasterController = nullptr;
    QPointer<SurveyComplexItem> _survey;
    QPointer<SimpleMissionItem> _leadInItem;
    QPointer<SimpleMissionItem> _leadOutItem;
    QPointer<SimpleMissionItem> _returnItem;
    QTimer _terrainTimer;
    QVariantList _flightPath;
    QList<QGeoCoordinate> _polygon;
    double _laneShiftM = 0.0;
    double _extraWidthM = 0.0;
    int _laneCount = 0;
    double _estimatedTimeS = std::numeric_limits<double>::quiet_NaN();
};
