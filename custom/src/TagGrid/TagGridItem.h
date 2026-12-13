#pragma once

#include <cmath>
#include <functional>
#include <limits>

#include <QtCore/QList>
#include <QtCore/QTimer>
#include <QtPositioning/QGeoCoordinate>

#include "Fact.h"
#include "TagGridPath.h"
#include "TransectStyleComplexItem.h"

class CustomSettings;

/// A tag grid plan's one mission item: a small grid ahead of the vehicle pose it was created from, with the legs
/// out to it and back (TagGridPath). The pose and the editor's values are the only state: every change lays the whole
/// path out again from them, so the lanes, the lead-in and lead-out and the return waypoint can't be edited, deleted
/// or moved apart. The values start from the settings and apply to this plan only.
///
/// Every built grid's flight path gets QGC's terrain query (the one Survey uses for terrain following), answered from
/// the downloaded terrain tiles or, when online, the elevation server. Terrain following is offered only once it has
/// answered: the height above ground starts as the vehicle's real height above the ground at the origin.
///
/// Saving writes the grid's waypoints as plain waypoint items, so a reloaded plan flies the same path but no longer
/// has the grid or its editor.
class TagGridItem : public TransectStyleComplexItem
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
    Q_PROPERTY(QVariantList outboundPath READ outboundPath NOTIFY outboundPathChanged)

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
    void createGrid(const TagGridPath::Params& params);

    Fact* laneDirection() { return &_laneDirectionFact; }

    Fact* width() { return &_widthFact; }

    Fact* depth() { return &_depthFact; }

    Fact* laneSpacing() { return &_laneSpacingFact; }

    Fact* cruiseSpeed() { return &_cruiseSpeedFact; }

    Fact* startSide() { return &_startSideFact; }

    Fact* terrainFollow() { return &_terrainFollowFact; }

    Fact* heightAboveGround() { return &_heightAboveGroundFact; }

    QString gridError() const { return _error; }

    int laneCount() const { return _laneCount; }

    double estimatedMinutes() const { return _estimatedTimeS / 60.0; }

    /// TagGridPath::estimatedTimeS() for flightPath(). The 20 minute limit (MAX_GRID_TIME_S) applies. NaN if the grid
    /// can't be laid out.
    double estimatedTimeS() const { return _estimatedTimeS; }

    /// The navigation waypoints flown, including the ones terrain following adds once QGC has the terrain heights
    int waypointCount() const { return _waypointCount; }

    /// The vehicle's position when the grid was created, then every waypoint of the grid: lead-in → lanes with their
    /// turnarounds → lead-out → the grid's origin, without the lead-in and lead-out along the heading. Empty if the
    /// grid can't be laid out.
    QList<QGeoCoordinate> flightPath() const { return _flightPath; }

    const TagGridPath::Params& params() const { return _params; }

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

    QVariantList outboundPath() const;

    /// The lowest planned AMSL altitude minus terrain along `path`: the planned altitude is interpolated linearly in
    /// distance along the path between the `planned` points (coordinates with AMSL altitudes, on the same path), and
    /// compared with every terrain height. path[0] is the origin, where the vehicle starts: on the leg out (the first
    /// segment) a height counts only where the clearance is lower than the vehicle's own at the origin, so the
    /// vehicle's height when the grid was made is never flagged. NaN if anything is missing.
    [[nodiscard]] static double lowestClearanceM(const QList<QGeoCoordinate>& path, const SegmentHeights& heights,
                                                 const QList<QGeoCoordinate>& planned);

    /// Replaces QGC's terrain query (tests stand in for missing terrain data)
    void setTerrainQuery(TerrainQuery terrainQuery) { _terrainQuery = std::move(terrainQuery); }

    /// The terrain query timeout for the following queries (tests shorten it)
    void setTerrainTimeoutMsecs(int msecs) { _terrainTimeoutMsecs = msecs; }

    /// A vertical distance in the app's unit, whole metres or feet, e.g. "120 m"
    static QString verticalDistanceText(double meters);

    /// The CustomPluginLog line written each time the grid is built, which the SITL scripts read: "Tag Grid: origin
    /// LAT, LON heading H alt … amsl … heightAboveGround … direction Along|Across", with the heading to 0.01°
    [[nodiscard]] static QString logLine(const TagGridPath::Params& params, int laneCount, int waypointCount,
                                         const QString& summary, const QString& error);

    // Overrides from ComplexMissionItem
    QString patternName() const final { return tr("Tag Grid"); }

    double profileEntryDistance() const final;

    /// Never loaded: save() writes plain waypoints
    bool load(const QJsonObject& complexObject, int sequenceNumber, QString& errorString) final;

    QString mapVisualQML() const final { return QStringLiteral("qrc:/qml/TagGridMapVisual.qml"); }

    // Overrides from TransectStyleComplexItem
    void save(QJsonArray& planItems) final;

    ReadyForSaveState readyForSaveState() const final;

    bool specifiesCoordinate() const final { return true; }

    double timeBetweenShots() final { return 0.0; }

    // Overrides from VisualMissionItem
    QString commandDescription() const final { return tr("Tag Grid"); }

    QString commandName() const final { return tr("Tag Grid"); }

    QString abbreviation() const final { return tr("G"); }

    /// Moves the whole grid, the return waypoint at its origin included, by as far as the first waypoint is from
    /// coordinate. The vehicle doesn't move with it: the flight path still starts where the grid was created.
    void setCoordinate(const QGeoCoordinate& coordinate) final;

    double additionalTimeDelay() const final { return 0.0; }

    /// Type name for MissionController::insertComplexMissionItem
    static constexpr const char* itemName = "TagGrid";
    /// Where the transect options are remembered, apart from the Plan view's Survey defaults
    static constexpr const char* settingsGroup = "TagGrid";

signals:
    void gridChanged();
    void terrainChanged();
    void outboundPathChanged();

private slots:
    void _rebuild();

    // Overrides from TransectStyleComplexItem
    void _rebuildTransectsPhase1() final;
    void _recalcCameraShots() final;
    QGeoCoordinate _flightPathStart() const final;

private:
    /// Lays the grid out from _params into the transects, the flight path and the estimate
    void _layOut();
    /// The transect options and the area polygon which go with the lanes
    void _applyTransectOptions();
    /// Counts the waypoints terrain following added, once QGC has the terrain heights
    void _updateTerrainWaypointEstimate();
    /// The 20 minute limit. @return false if the grid is over it and can't be flown
    bool _checkTimeLimit();
    void _applyMissionSpeed();
    /// Leaves the item without lanes or polygon, so the plan can't be uploaded
    void _fail(const QString& error);

    bool _ready() const { return _created && _error.isEmpty(); }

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
    TagGridPath::Params _params;
    /// Where the vehicle was when the grid was created, and is when the mission starts
    QGeoCoordinate _startPosition;
    bool _created = false;
    bool _updatingFacts = false;
    bool _layingOut = false;
    bool _applyingTransectOptions = false;
    QString _error;
    QList<TagGridPath::Lane> _lanes;
    QList<QGeoCoordinate> _flightPath;
    int _laneCount = 0;
    int _waypointCount = 0;
    double _estimatedTimeS = std::numeric_limits<double>::quiet_NaN();

    Fact _laneDirectionFact;
    Fact _widthFact;
    Fact _depthFact;
    Fact _laneSpacingFact;
    Fact _cruiseSpeedFact;
    Fact _startSideFact;
    Fact _terrainFollowFact;
    Fact _heightAboveGroundFact;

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
