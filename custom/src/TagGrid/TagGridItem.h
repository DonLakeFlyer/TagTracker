#pragma once

#include <cmath>
#include <functional>
#include <limits>

#include <QtCore/QList>
#include <QtCore/QTimer>
#include <QtPositioning/QGeoCoordinate>

#include "AutoGridSurveyBuilder.h"
#include "Fact.h"
#include "SurveyComplexItem.h"

class CustomSettings;

/// The Survey of a tag grid plan: a small grid ahead of the vehicle pose it was created from. Its editor
/// shows the grid's values instead of Survey's options, and every change rebuilds the grid (AutoGridSurveyBuilder).
/// The values start from the settings and apply to this plan only.
///
/// Every built grid's flight path gets QGC's terrain query (the one Survey uses for terrain following), answered from
/// the downloaded terrain tiles or, when online, the elevation server. Terrain following is offered only once it has
/// answered: the height above ground starts as the vehicle's real height above the ground at the origin.
///
/// Saving writes a plain Survey, so a reloaded plan flies the same path but opens with Survey's own editor.
class TagGridItem : public SurveyComplexItem
{
    Q_OBJECT

    Q_PROPERTY(Fact* laneDirection READ laneDirection CONSTANT)
    Q_PROPERTY(Fact* width READ width CONSTANT)
    Q_PROPERTY(Fact* depth READ depth CONSTANT)
    Q_PROPERTY(Fact* laneSpacing READ laneSpacing CONSTANT)
    Q_PROPERTY(Fact* cruiseSpeed READ cruiseSpeed CONSTANT)
    Q_PROPERTY(Fact* startSide READ startSide CONSTANT)
    Q_PROPERTY(Fact* terrainFollow READ terrainFollow CONSTANT)
    Q_PROPERTY(Fact* heightAboveGround READ heightAboveGround CONSTANT)
    /// Why the grid can't be flown, empty when it can
    Q_PROPERTY(QString gridError READ gridError NOTIFY gridChanged)
    Q_PROPERTY(int laneCount READ laneCount NOTIFY gridChanged)
    Q_PROPERTY(double estimatedMinutes READ estimatedMinutes NOTIFY gridChanged)
    /// "6 lanes, about 3.4 min, alt 30 m", or "…, 38 m above terrain", in the app's units. Empty if it can't be flown.
    Q_PROPERTY(QString summary READ summary NOTIFY gridChanged)
    /// Terrain following can be turned on: the terrain heights and the height above ground are known
    Q_PROPERTY(bool terrainFollowAvailable READ terrainFollowAvailable NOTIFY terrainChanged)
    /// Why terrain following can't be turned on yet, or "Getting terrain heights…". Empty otherwise.
    Q_PROPERTY(QString terrainStatus READ terrainStatus NOTIFY terrainChanged)
    /// The height above ground is over HEIGHT_SOFT_MAX_M with terrain following: a warning only. Empty otherwise.
    Q_PROPERTY(QString heightWarning READ heightWarning NOTIFY gridChanged)
    /// Below MIN_TERRAIN_CLEARANCE_M: a warning only
    Q_PROPERTY(bool clearanceLow READ clearanceLow NOTIFY terrainChanged)
    /// "Lowest clearance 35 m", with the low-clearance warning when low. Empty until known.
    Q_PROPERTY(QString clearanceText READ clearanceText NOTIFY terrainChanged)
    /// Without terrain data for the path: the altitude it must clear terrain at. Empty otherwise.
    Q_PROPERTY(QString terrainUnavailableText READ terrainUnavailableText NOTIFY terrainChanged)

public:
    TagGridItem(PlanMasterController* masterController, bool flyView, CustomSettings* settings);

    /// Terrain heights (AMSL) along each segment of a path, as QGC's TerrainPolyPathQuery gives them: segment i from
    /// point i to i + 1, evenly spaced, its first and last heights at its ends
    using SegmentHeights = QList<QList<double>>;

    /// Asks, asynchronously, for the terrain heights along a flight path
    using TerrainQuery = std::function<void(const QList<QGeoCoordinate>& path,
                                            std::function<void(bool success, const SegmentHeights& heights)> done)>;

    /// No answer from the terrain query within this counts as no terrain data
    static constexpr int TERRAIN_TIMEOUT_MS = 10000;
    /// Above this height above ground the editor warns (the usual 120 m / 400 ft legal ceiling); it can still be flown
    static constexpr double HEIGHT_SOFT_MAX_M = 120.0;
    /// Below this lowest clearance over terrain the editor warns in red; the grid can still be flown
    static constexpr double MIN_TERRAIN_CLEARANCE_M = 20.0;

    /// Builds the grid from a vehicle pose and the settings' values. The item must already be in the mission.
    /// Without a height above ground in the params, it is filled in from the first terrain answer: the vehicle's AMSL
    /// altitude at creation minus the terrain height at the origin, to the metre.
    void createGrid(const AutoGridSurvey::Params& params);

    Fact* laneDirection() { return &_laneDirectionFact; }

    Fact* width() { return &_widthFact; }

    Fact* depth() { return &_depthFact; }

    Fact* laneSpacing() { return &_laneSpacingFact; }

    Fact* cruiseSpeed() { return &_cruiseSpeedFact; }

    Fact* startSide() { return &_startSideFact; }

    Fact* terrainFollow() { return &_terrainFollowFact; }

    Fact* heightAboveGround() { return &_heightAboveGroundFact; }

    QString gridError() const { return _builder.error(); }

    int laneCount() const { return _builder.laneCount(); }

    double estimatedMinutes() const { return _builder.estimatedTimeS() / 60.0; }

    QString summary() const;

    /// The last terrain query found terrain heights for the whole flight path
    bool terrainAvailable() const { return _terrainAvailable; }

    /// A terrain query for the current grid is waiting for its answer
    bool terrainChecking() const { return _terrainChecking; }

    /// The last terrain query failed or timed out
    bool terrainUnavailable() const { return _terrainAnswered && !_terrainAvailable; }

    bool terrainFollowAvailable() const;

    QString terrainStatus() const;

    QString heightWarning() const;

    /// Lowest planned altitude above terrain along the whole flight path, the legs out and back included (metres); on
    /// the leg out, only where it is lower than the vehicle's own clearance at the origin. NaN until the current
    /// grid's terrain heights and its planned altitudes are both known.
    double lowestClearance() const { return _lowestClearanceM; }

    bool clearanceLow() const
    {
        return std::isfinite(_lowestClearanceM) && (_lowestClearanceM < MIN_TERRAIN_CLEARANCE_M);
    }

    /// Rounded down, in the app's vertical unit
    QString clearanceText() const;

    /// "Terrain data unavailable. Make sure the whole flight path clears terrain at 517 m MSL.": the grid's planned
    /// AMSL altitude (the plan's home AMSL plus the relative altitude) in the app's vertical unit
    QString terrainUnavailableText() const;

    /// The lowest planned AMSL altitude minus terrain along `path`: the planned altitude is interpolated linearly in
    /// distance along the path between the `planned` points (coordinates with AMSL altitudes, on the same path), and
    /// compared with every terrain height. path[0] is the origin, where the vehicle starts: on the leg out (the first
    /// segment) a height counts only where the clearance is lower than the vehicle's own at the origin, so the
    /// vehicle's height when the grid was made is never flagged. NaN if anything is missing.
    [[nodiscard]] static double lowestClearanceM(const QList<QGeoCoordinate>& path, const SegmentHeights& heights,
                                                 const QList<QGeoCoordinate>& planned);

    const AutoGridSurveyBuilder& builder() const { return _builder; }

    /// Replaces QGC's terrain query (tests stand in for missing terrain data)
    void setTerrainQuery(TerrainQuery terrainQuery) { _terrainQuery = std::move(terrainQuery); }

    /// The terrain query timeout for the following queries (tests shorten it)
    void setTerrainTimeoutMsecs(int msecs) { _terrainTimeoutMsecs = msecs; }

    /// A vertical distance in the app's unit, whole metres or feet, e.g. "120 m"
    static QString verticalDistanceText(double meters);

    /// The CustomPluginLog line written each time the grid is built, which the SITL scripts read: "Tag Grid: origin
    /// LAT, LON heading H alt … amsl … heightAboveGround … direction Along|Across", with the heading to 0.01°
    [[nodiscard]] static QString logLine(const AutoGridSurvey::Params& params, int laneCount, int waypointCount,
                                         const QString& summary, const QString& error);

    /// Type name for MissionController::insertComplexMissionItem
    static constexpr const char* itemName = "TagGrid";

signals:
    void gridChanged();
    void terrainChanged();

private slots:
    void _rebuild();

private:
    void _queryTerrain();
    void _terrainTimedOut();
    /// The planned flight: the origin at the vehicle's AMSL altitude, then every waypoint the grid flies with its AMSL
    /// altitude. Empty until the grid is built and every altitude is known (terrain-calculated ones included).
    QList<QGeoCoordinate> _plannedAmslPath();
    void _updateClearance();
    /// The plan's home AMSL altitude: relative altitudes are above it
    double _homeAmslM() const;
    void _terrainQueryAnswered(int queryId, bool success, const SegmentHeights& heights);

    CustomSettings* _settings = nullptr;
    AutoGridSurvey::Params _params;
    bool _created = false;
    bool _updatingFacts = false;

    Fact _laneDirectionFact;
    Fact _widthFact;
    Fact _depthFact;
    Fact _laneSpacingFact;
    Fact _cruiseSpeedFact;
    Fact _startSideFact;
    Fact _terrainFollowFact;
    Fact _heightAboveGroundFact;

    AutoGridSurveyBuilder _builder;

    TerrainQuery _terrainQuery;
    QTimer _terrainTimer;
    int _terrainTimeoutMsecs = TERRAIN_TIMEOUT_MS;
    int _terrainQueryId = 0;
    bool _terrainChecking = false;
    bool _terrainAnswered = false;
    bool _terrainAvailable = false;
    /// The current grid's flight path and, once answered, its terrain heights
    QList<QGeoCoordinate> _terrainPath;
    SegmentHeights _terrainHeights;
    double _lowestClearanceM = std::numeric_limits<double>::quiet_NaN();
};
