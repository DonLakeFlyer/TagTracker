#pragma once

#include <cmath>
#include <functional>
#include <memory>

#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QTimer>
#include <QtCore/QVariantList>
#include <QtCore/QtNumeric>
#include <QtPositioning/QGeoCoordinate>

#include "AutoGridSurveyBuilder.h"

class MissionController;
class MissionItem;

/// The Auto Grid preview (docs/AUTO_GRID_SPEC.md §6 step 3, §14): from tapping Grid until the grid machine takes over.
///
/// Tap latches the pose and opens the editor panel (editing). Start grid opens the confirm slider (confirming).
/// Sliding hands the plan to the grid machine (confirmed), and the preview stays drawn until QGC draws the uploaded
/// mission. Cancel at any point clears it. Lane direction, width, depth, lane spacing and terrain following change for
/// this grid only, and every change rebuilds the survey (AutoGridSurveyBuilder), its path and the confirm text. Lanes
/// across the heading keep the depth a whole number of lane spacings; lanes along it keep the width an odd number of
/// them (an even lane count). Nothing is sent to the vehicle.
///
/// Every grid's flight path gets QGC's terrain query whenever the card is open: the same query Survey makes for a
/// terrain-following path, answered from the downloaded terrain tiles or, when online, the elevation server. QGC has
/// no up-front "terrain available" flag, only that query. Its answer offers terrain following, and gives the lowest
/// clearance over terrain along the whole planned path. No answer within the terrain timeout counts as no data.
/// Neither a low clearance nor missing terrain data blocks Start grid.
class AutoGridPreview : public QObject
{
    Q_OBJECT
    Q_MOC_INCLUDE("MissionController.h")

    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool editing READ editing NOTIFY changed)
    Q_PROPERTY(bool confirming READ confirming NOTIFY changed)
    Q_PROPERTY(bool confirmed READ confirmed NOTIFY changed)
    Q_PROPERTY(bool valid READ valid NOTIFY changed)
    Q_PROPERTY(bool building READ building NOTIFY changed)
    Q_PROPERTY(double width READ width NOTIFY changed)
    Q_PROPERTY(double depth READ depth NOTIFY changed)
    Q_PROPERTY(int laneCount READ laneCount NOTIFY changed)
    Q_PROPERTY(double spacing READ spacing NOTIFY changed)
    Q_PROPERTY(double widthMin READ widthMin NOTIFY changed)
    Q_PROPERTY(double widthMax READ widthMax NOTIFY changed)
    Q_PROPERTY(double depthMin READ depthMin NOTIFY changed)
    Q_PROPERTY(double depthMax READ depthMax NOTIFY changed)
    Q_PROPERTY(double spacingMin READ spacingMin NOTIFY changed)
    Q_PROPERTY(double spacingMax READ spacingMax NOTIFY changed)
    Q_PROPERTY(double speed READ speed NOTIFY changed)
    Q_PROPERTY(double speedMin READ speedMin NOTIFY changed)
    Q_PROPERTY(double speedMax READ speedMax NOTIFY changed)
    Q_PROPERTY(double heightAboveGround READ heightAboveGround NOTIFY changed)
    Q_PROPERTY(double heightMin READ heightMin CONSTANT)
    Q_PROPERTY(double heightSoftMax READ heightSoftMax CONSTANT)
    Q_PROPERTY(bool heightAboveSoftMax READ heightAboveSoftMax NOTIFY changed)
    Q_PROPERTY(bool lanesAlong READ lanesAlong NOTIFY changed)
    Q_PROPERTY(bool terrainFollow READ terrainFollow NOTIFY changed)
    Q_PROPERTY(bool terrainAvailable READ terrainAvailable NOTIFY changed)
    Q_PROPERTY(bool terrainChecking READ terrainChecking NOTIFY changed)
    Q_PROPERTY(bool terrainUnavailable READ terrainUnavailable NOTIFY changed)
    Q_PROPERTY(double lowestClearance READ lowestClearance NOTIFY changed)
    Q_PROPERTY(bool clearanceLow READ clearanceLow NOTIFY changed)
    /// Display text in the app's units (QGC's unit settings); the values themselves are SI
    Q_PROPERTY(QString widthText READ widthText NOTIFY changed)
    Q_PROPERTY(QString depthText READ depthText NOTIFY changed)
    Q_PROPERTY(QString spacingText READ spacingText NOTIFY changed)
    Q_PROPERTY(QString speedText READ speedText NOTIFY changed)
    Q_PROPERTY(QString heightText READ heightText NOTIFY changed)
    Q_PROPERTY(QString heightWarning READ heightWarning NOTIFY changed)
    Q_PROPERTY(QString clearanceText READ clearanceText NOTIFY changed)
    Q_PROPERTY(QString terrainUnavailableText READ terrainUnavailableText NOTIFY changed)
    Q_PROPERTY(QString summary READ summary NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString confirmMessage READ confirmMessage NOTIFY changed)
    Q_PROPERTY(QGeoCoordinate origin READ origin NOTIFY changed)
    Q_PROPERTY(QVariantList path READ path NOTIFY changed)
    Q_PROPERTY(QVariantList outline READ outline NOTIFY changed)
    /// The in-memory plan's MissionController, for QGC's terrain profile. Null when inactive.
    Q_PROPERTY(MissionController* missionController READ missionController NOTIFY changed)

public:
    /// The settings' min/max for the three adjustable values
    struct Limits
    {
        double widthMin = 0.0;
        double widthMax = 0.0;
        double depthMin = 0.0;
        double depthMax = 0.0;
        double spacingMin = 0.0;
        double spacingMax = 0.0;
    };

    /// Terrain heights (AMSL) along each segment of a path, as QGC's TerrainPolyPathQuery gives them: segment i from
    /// point i to i + 1, evenly spaced, its first and last heights at its ends
    using SegmentHeights = QList<QList<double>>;

    /// Answers, asynchronously, whether terrain heights are available for every point of a flight path, and if so
    /// the heights along it
    using TerrainCheck = std::function<void(const QList<QGeoCoordinate>& path,
                                            std::function<void(bool available, const SegmentHeights& heights)> done)>;

    /// The lane length steps by this, independently of the spacing: the width across the heading, the depth along it.
    /// Across the heading the depth steps by one lane spacing; along it the width steps by two (an even lane count).
    static constexpr double WIDTH_STEP_M = 20.0;
    static constexpr double SPACING_STEP_M = 5.0;
    static constexpr double SPEED_STEP_MS = 1.0;
    static constexpr double SPEED_MIN_MS = 1.0;
    /// Speed limit when the vehicle has no MPC_XY_VEL_MAX
    static constexpr double DEFAULT_SPEED_MAX_MS = 12.0;
    static constexpr double HEIGHT_STEP_M = 5.0;
    /// Above this the card warns (the usual 120 m / 400 ft legal ceiling), but the grid can still be started
    static constexpr double HEIGHT_SOFT_MAX_M = 120.0;
    /// Confirm refuses when the vehicle is further than this from the latched origin
    static constexpr double MAX_ORIGIN_MOVE_M = 10.0;
    /// Below this lowest clearance over terrain the card warns in red, but the grid can still be started
    static constexpr double MIN_TERRAIN_CLEARANCE_M = 20.0;

    explicit AutoGridPreview(QObject* parent = nullptr);
    ~AutoGridPreview() override;

    /// Tap: latches the params (pose plus the settings' values), snaps the lanes' span to whole lanes, builds the
    /// survey, checks terrain availability and opens the editor. Terrain following starts off. The height above ground
    /// is filled in when the terrain check first succeeds: the AMSL altitude latched at the tap minus the terrain
    /// height at the origin (the relative altitude if either is unknown).
    void start(const AutoGridSurvey::Params& latched, const Limits& limits);

    /// Start grid: closes the editor for the confirm slider. False (and no change) unless editing a valid grid.
    Q_INVOKABLE bool requestConfirm();

    /// Slid to confirm: the grid machine has the plan. The preview stays drawn until clear().
    void setConfirmed();

    /// Ends the preview (Cancel, slider cancelled or closed, refused confirm, or the uploaded mission is drawn).
    Q_INVOKABLE void clear();

    /// While editing: steps the value by `steps` × its step, clamped to the limits, then rebuilds. A spacing change
    /// re-snaps the lanes' span (depth across the heading, width along it) within the limits.
    Q_INVOKABLE void adjustWidth(int steps);
    Q_INVOKABLE void adjustDepth(int steps);
    Q_INVOKABLE void adjustSpacing(int steps);
    /// Speed: SPEED_STEP_MS steps, SPEED_MIN_MS … speedMax()
    Q_INVOKABLE void adjustSpeed(int steps);
    /// Height above ground (terrain following only): HEIGHT_STEP_M steps, at least heightMin()
    Q_INVOKABLE void adjustHeightAboveGround(int steps);

    /// While editing: terrain following on or off. On is refused while terrain isn't available.
    Q_INVOKABLE void setTerrainFollow(bool terrainFollow);

    /// While editing: lanes along the heading or across it. Snaps the new lanes' span, then rebuilds.
    Q_INVOKABLE void setLanesAlong(bool lanesAlong);

    /// Adds the "detection is not running" warning to the confirm text when false.
    void setDetectionRunning(bool running);

    /// Replaces QGC's terrain query (tests stand in for missing terrain data).
    void setTerrainCheck(TerrainCheck terrainCheck);

    /// The builder's terrain timeout, and the terrain check's, for the following rebuilds (tests shorten it).
    void setTerrainTimeoutMsecs(int msecs) { _terrainTimeoutMsecs = msecs; }

    /// True when `current` is more than MAX_ORIGIN_MOVE_M from the latched origin (or either position is invalid).
    [[nodiscard]] bool movedTooFar(const QGeoCoordinate& current) const;

    /// The plan to upload, as QGC sends it (see AutoGridSurveyBuilder::planItems). Empty unless valid().
    [[nodiscard]] QList<MissionItem*> planItems(QObject* missionItemParent = nullptr) const;

    bool active() const { return _stage != Stage::Idle; }

    bool editing() const { return _stage == Stage::Editing; }

    bool confirming() const { return _stage == Stage::Confirming; }

    bool confirmed() const { return _stage == Stage::Confirmed; }

    bool valid() const { return active() && _builder && _builder->ready(); }

    /// Waiting for terrain heights before the grid can start
    bool building() const
    {
        return active() && _builder && (_builder->state() == AutoGridSurveyBuilder::State::Building);
    }

    double width() const { return _params.widthM; }

    double depth() const { return _params.depthM; }

    double spacing() const { return _params.spacingM; }

    /// Effective: along the heading, the smallest odd number of lane spacings at or above the settings' minimum
    double widthMin() const;

    /// Effective: along the heading, the largest odd number of lane spacings at or below the settings' maximum
    double widthMax() const;

    /// Survey's lane (transect) count
    int laneCount() const { return (active() && _builder) ? _builder->laneCount() : 0; }

    /// Effective: across the heading, the smallest whole number of lanes (at least one spacing) at or above the
    /// settings' minimum
    double depthMin() const;

    /// Effective: across the heading, the largest whole number of lanes at or below the settings' maximum
    double depthMax() const;

    double spacingMin() const { return _limits.spacingMin; }

    double speed() const { return _params.cruiseSpeedMS; }

    double speedMin() const { return SPEED_MIN_MS; }

    /// MPC_XY_VEL_MAX when the vehicle has it, otherwise DEFAULT_SPEED_MAX_MS
    double speedMax() const;

    /// NaN until the first terrain check of this tap succeeds
    double heightAboveGround() const { return _params.heightAboveGroundM; }

    double heightMin() const { return AutoGridSurvey::MIN_GRID_ALTITUDE_M; }

    double heightSoftMax() const { return HEIGHT_SOFT_MAX_M; }

    /// Terrain following at a height above ground over HEIGHT_SOFT_MAX_M: a warning only, never a refusal
    bool heightAboveSoftMax() const
    {
        return active() && _params.terrainFollow && (_params.heightAboveGroundM > HEIGHT_SOFT_MAX_M);
    }

    /// Effective: one spacing must fit within the settings' maximum for the lanes' span
    double spacingMax() const;

    bool lanesAlong() const { return AutoGridSurvey::lanesAlong(_params); }

    bool terrainFollow() const { return _params.terrainFollow; }

    /// The last terrain check of this tap found terrain heights for the whole path
    bool terrainAvailable() const { return active() && _terrainAvailable; }

    /// A terrain check for the current grid is waiting for its answer
    bool terrainChecking() const { return active() && _terrainChecking; }

    /// The last terrain check of this tap found no terrain data, or timed out
    bool terrainUnavailable() const { return active() && _terrainAnswered && !_terrainAvailable; }

    /// Lowest planned altitude above terrain along the whole flight path, legs out and back included (metres). NaN
    /// until the current grid's terrain heights and plan are both known, or if the vehicle's AMSL altitude isn't.
    double lowestClearance() const { return active() ? _lowestClearanceM : qQNaN(); }

    /// lowestClearance() below MIN_TERRAIN_CLEARANCE_M: a warning only, never a refusal
    bool clearanceLow() const
    {
        return std::isfinite(lowestClearance()) && (_lowestClearanceM < MIN_TERRAIN_CLEARANCE_M);
    }

    /// "Lowest clearance 35 m" (rounded down, in the app's vertical unit), with the low-clearance warning when low.
    /// Empty while checking, without terrain data, or without a plan to fly.
    QString clearanceText() const;

    /// Without terrain data: "Terrain data unavailable. Make sure the whole flight path clears terrain at 517 m MSL."
    /// (the grid's planned AMSL altitude in the app's vertical unit). Empty otherwise.
    QString terrainUnavailableText() const;

    /// The lowest planned AMSL altitude minus terrain along `path`: the planned altitude is interpolated linearly in
    /// distance along the path between the `planned` points (coordinates with AMSL altitudes, on the same path), and
    /// compared with every terrain height. NaN if anything is missing.
    [[nodiscard]] static double lowestClearanceM(const QList<QGeoCoordinate>& path, const SegmentHeights& heights,
                                                 const QList<QGeoCoordinate>& planned);

    /// The summary line in the app's units, e.g. "328×328 ft, 66 ft lanes, ~2.6 min, alt 98 ft". Equal to the
    /// builder's (metric) summary when the app's units are metric.
    QString summary() const;

    /// Width, with Survey's lane count along the heading, e.g. "328 ft (6 lanes)"
    QString widthText() const;

    /// Depth, with Survey's lane count across the heading, e.g. "328 ft (6 lanes)"
    QString depthText() const;

    QString spacingText() const { return horizontalDistanceText(_params.spacingM); }

    QString speedText() const { return speedDisplayText(_params.cruiseSpeedMS); }

    QString heightText() const { return verticalDistanceText(_params.heightAboveGroundM); }

    /// The soft-maximum warning, in the app's vertical unit first: "Above 394 ft (120 m): check the legal ceiling."
    QString heightWarning() const;

    /// A horizontal distance in the app's unit: metres to 0.1 m (trailing ".0" dropped), feet whole
    static QString horizontalDistanceText(double meters);

    /// A vertical distance in the app's unit, whole metres or feet
    static QString verticalDistanceText(double meters);

    /// A speed in the app's unit to one decimal, then the mph reference unless the app's unit is mph:
    /// "6.0 m/s (13 mph)", "19.7 ft/s (13 mph)", "13.4 mph"
    static QString speedDisplayText(double metersPerSecond);

    /// The summary line for these params and time in the app's units
    static QString summaryText(const AutoGridSurvey::Params& params, double estimatedTimeS);

    /// Why the grid can't start, empty when valid, building or inactive
    QString error() const;

    QString confirmMessage() const;

    QGeoCoordinate origin() const { return active() ? _params.origin : QGeoCoordinate(); }

    QVariantList path() const { return (active() && _builder) ? _builder->flightPath() : QVariantList(); }

    QVariantList outline() const { return _outline; }

    MissionController* missionController() const;

    const AutoGridSurvey::Params& params() const { return _params; }

    const AutoGridSurveyBuilder* builder() const { return _builder.get(); }

signals:
    void changed();

private:
    enum class Stage
    {
        Idle,
        Editing,
        Confirming,
        Confirmed,
    };

    void _adjust(double& value, int steps, double step, double low, double high);
    /// Across the heading, the depth to the nearest whole number of lane spacings within depthMin()..depthMax();
    /// along it, the width to the nearest odd number within widthMin()..widthMax()
    void _snapLaneSpan();
    /// The planned flight: the origin at the vehicle's AMSL altitude at the tap, then every waypoint the plan flies,
    /// with its AMSL altitude. Empty unless the builder is ready and the altitudes are known.
    QList<QGeoCoordinate> _plannedAmslPath() const;
    void _updateClearance();
    void _rebuild();
    /// Hands the current builder to deleteLater, after QML has let go of its MissionController
    void _retireBuilder(std::unique_ptr<AutoGridSurveyBuilder> builder);
    void _checkTerrain();
    void _terrainChecked(int checkId, bool available, const SegmentHeights& heights);
    /// The card's text follows a units change while it's open
    void _watchUnitsSettings();

    Stage _stage = Stage::Idle;
    bool _detectionRunning = false;
    bool _terrainAvailable = false;
    bool _terrainAnswered = false;
    bool _terrainChecking = false;
    int _terrainCheckId = 0;
    QTimer _terrainCheckTimer;
    /// The current grid's flight path and its terrain heights, once answered
    QList<QGeoCoordinate> _terrainPath;
    SegmentHeights _terrainHeights;
    double _lowestClearanceM = qQNaN();
    int _terrainTimeoutMsecs = AutoGridSurveyBuilder::kTerrainTimeoutMsecs;
    AutoGridSurvey::Params _params;
    Limits _limits;
    std::unique_ptr<AutoGridSurveyBuilder> _builder;
    QVariantList _outline;
    TerrainCheck _terrainCheck;
};
