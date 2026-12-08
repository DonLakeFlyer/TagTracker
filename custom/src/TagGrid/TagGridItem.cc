#include "TagGridItem.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <QtCore/QPointF>
#include <QtCore/QtNumeric>

#include "CustomLoggingCategory.h"
#include "CustomSettings.h"
#include "FactMetaData.h"
#include "MissionController.h"
#include "MissionItem.h"
#include "PlanMasterController.h"
#include "QGCMAVLink.h"
#include "SettingsManager.h"
#include "SimpleMissionItem.h"
#include "TerrainQuery.h"
#include "UnitsSettings.h"

namespace {

/// The planned AMSL altitude `distance` along a path of (distance, altitude) points, linear between them
double tagGridPlannedAmslAt(const QList<QPointF>& profile, double distance)
{
    if (distance <= profile.first().x()) {
        return profile.first().y();
    }
    for (qsizetype i = 1; i < profile.count(); i++) {
        const QPointF& from = profile[i - 1];
        const QPointF& to = profile[i];
        if (distance <= to.x()) {
            const double span = to.x() - from.x();
            return (span > 0.0) ? (from.y() + (to.y() - from.y()) * (distance - from.x()) / span) : to.y();
        }
    }
    return profile.last().y();
}

}  // namespace

TagGridItem::TagGridItem(PlanMasterController* masterController, bool flyView, CustomSettings* settings)
    : SurveyComplexItem(masterController, flyView, QString())
    , _settings(settings)
    , _laneDirectionFact(0, QStringLiteral("laneDirection"), FactMetaData::valueTypeUint32, this)
    , _widthFact(0, QStringLiteral("width"), FactMetaData::valueTypeDouble, this)
    , _depthFact(0, QStringLiteral("depth"), FactMetaData::valueTypeDouble, this)
    , _laneSpacingFact(0, QStringLiteral("laneSpacing"), FactMetaData::valueTypeDouble, this)
    , _cruiseSpeedFact(0, QStringLiteral("cruiseSpeed"), FactMetaData::valueTypeDouble, this)
    , _startSideFact(0, QStringLiteral("startSide"), FactMetaData::valueTypeUint32, this)
    , _terrainFollowFact(0, QStringLiteral("terrainFollow"), FactMetaData::valueTypeBool, this)
    , _heightAboveGroundFact(0, QStringLiteral("heightAboveGround"), FactMetaData::valueTypeDouble, this)
    , _builder(masterController, this)
{
    _editorQml = QStringLiteral("qrc:/qml/TagGridEditor.qml");

    // The settings' ranges, units and enums, without their stored values
    _laneDirectionFact.setMetaData(_settings->gridLaneDirection()->metaData());
    _widthFact.setMetaData(_settings->gridWidth()->metaData());
    _depthFact.setMetaData(_settings->gridDepth()->metaData());
    _laneSpacingFact.setMetaData(_settings->gridLaneSpacing()->metaData());
    _cruiseSpeedFact.setMetaData(_settings->gridCruiseSpeed()->metaData());
    _startSideFact.setMetaData(_settings->gridStartSide()->metaData());

    // A new Fact holds the int 0, which setRawValue(false) leaves in place (QVariant compares them equal). QML's
    // FactCheckBoxSlider shows anything but a bool false as checked, so the box would show ticked over a grid built
    // without terrain following.
    _terrainFollowFact.forceSetRawValue(false);
    FactMetaData* const heightMetaData = _heightAboveGroundFact.metaData();
    heightMetaData->setRawUnits(QStringLiteral("m"));
    heightMetaData->setDecimalPlaces(0);
    heightMetaData->setRawMin(AutoGridSurvey::MIN_GRID_ALTITUDE_M);
    // The editor's slider stops at the usual 120 m legal ceiling; a greater height can still be typed
    heightMetaData->setRawUserMax(HEIGHT_SOFT_MAX_M);

    for (Fact* fact : {&_laneDirectionFact, &_widthFact, &_depthFact, &_laneSpacingFact, &_cruiseSpeedFact,
                       &_startSideFact, &_terrainFollowFact, &_heightAboveGroundFact}) {
        connect(fact, &Fact::rawValueChanged, this, &TagGridItem::_rebuild);
    }

    // QGC's own terrain query for a path: the one Survey uses for terrain following
    _terrainQuery = [this](const QList<QGeoCoordinate>& path,
                           std::function<void(bool success, const SegmentHeights& heights)> done) {
        auto* const query = new TerrainPolyPathQuery(true /* autoDelete */);
        connect(query, &TerrainPolyPathQuery::terrainDataReceived, this,
                [done](bool success, const QList<TerrainPathQuery::PathHeightInfo_t>& pathHeights) {
                    SegmentHeights heights;
                    if (success) {
                        for (const TerrainPathQuery::PathHeightInfo_t& segment : pathHeights) {
                            heights.append(segment.heights);
                        }
                    }
                    done(success, heights);
                });
        query->requestData(path);
    };

    _terrainTimer.setSingleShot(true);
    connect(&_terrainTimer, &QTimer::timeout, this, &TagGridItem::_terrainTimedOut);

    // Terrain-calculated altitudes arrive after the build, and relative ones move with home
    connect(this, &VisualMissionItem::readyForSaveStateChanged, this, &TagGridItem::_updateClearance);
    if (masterController) {
        connect(masterController->missionController(), &MissionController::plannedHomePositionChanged, this,
                &TagGridItem::_updateClearance);
    }

    // The editor's text follows a change of the app's vertical unit
    Fact* const verticalUnits = SettingsManager::instance()->unitsSettings()->verticalDistanceUnits();
    connect(verticalUnits, &Fact::rawValueChanged, this, &TagGridItem::gridChanged);
    connect(verticalUnits, &Fact::rawValueChanged, this, &TagGridItem::terrainChanged);
}

void TagGridItem::createGrid(const AutoGridSurvey::Params& params)
{
    _params = params;
    _created = true;

    // A new grid: answers for an earlier one are stale
    _terrainQueryId++;
    _terrainTimer.stop();
    _terrainChecking = false;
    _terrainAnswered = false;
    _terrainAvailable = false;
    _terrainPath.clear();
    _terrainHeights.clear();
    _lowestClearanceM = qQNaN();

    _updatingFacts = true;
    _laneDirectionFact.setRawValue(AutoGridSurvey::lanesAlong(params) ? CustomSettings::GridLanesAlong
                                                                      : CustomSettings::GridLanesAcross);
    _widthFact.setRawValue(params.widthM);
    _depthFact.setRawValue(params.depthM);
    _laneSpacingFact.setRawValue(params.spacingM);
    _cruiseSpeedFact.setRawValue(params.cruiseSpeedMS);
    _startSideFact.setRawValue((params.startSide == AutoGridSurvey::StartSide::Right) ? CustomSettings::GridStartRight
                                                                                      : CustomSettings::GridStartLeft);
    _terrainFollowFact.setRawValue(params.terrainFollow);
    // Never the height above home, which over sloping ground is tens of metres out: unknown until the terrain
    // query answers
    _heightAboveGroundFact.setRawValue(params.heightAboveGroundM);
    _updatingFacts = false;

    _rebuild();
}

QString TagGridItem::summary() const
{
    if (!_builder.ready()) {
        return QString();
    }
    const QString altitude = _params.terrainFollow
                                 ? tr("%1 above terrain").arg(verticalDistanceText(_params.heightAboveGroundM))
                                 : tr("alt %1").arg(verticalDistanceText(_params.altitudeM));
    return tr("%1 lanes, about %2 min, %3").arg(laneCount()).arg(QString::number(estimatedMinutes(), 'f', 1), altitude);
}

bool TagGridItem::terrainFollowAvailable() const
{
    return _terrainAvailable && std::isfinite(_heightAboveGroundFact.rawValue().toDouble());
}

QString TagGridItem::terrainStatus() const
{
    if (terrainFollowAvailable()) {
        return QString();
    }
    if (_terrainChecking) {
        return tr("Getting terrain heights…");
    }
    if (terrainUnavailable()) {
        return tr("No terrain data for this grid (not downloaded, or offline).");
    }
    if (_terrainAvailable) {
        return tr("Terrain following needs the vehicle's altitude above sea level.");
    }
    return QString();
}

QString TagGridItem::heightWarning() const
{
    if (!_params.terrainFollow || !(_params.heightAboveGroundM > HEIGHT_SOFT_MAX_M)) {
        return QString();
    }
    const QString meters = QString::number(HEIGHT_SOFT_MAX_M, 'f', 0);
    if (FactMetaData::appSettingsVerticalDistanceUnitsString() == QStringLiteral("m")) {
        // The usual ceiling is 400 ft; 120 m is its rounded metric equivalent
        return tr("Above %1 m (400 ft): check the legal ceiling.").arg(meters);
    }
    return tr("Above %1 (%2 m): check the legal ceiling.").arg(verticalDistanceText(HEIGHT_SOFT_MAX_M), meters);
}

QString TagGridItem::clearanceText() const
{
    if (!std::isfinite(_lowestClearanceM)) {
        return QString();
    }
    // Rounded down: never shown higher than it is
    const double clearance =
        std::floor(FactMetaData::metersToAppSettingsVerticalDistanceUnits(_lowestClearanceM).toDouble());
    const QString text =
        tr("Lowest clearance %1 %2")
            .arg(QString::number(clearance, 'f', 0), FactMetaData::appSettingsVerticalDistanceUnitsString());
    return clearanceLow() ? tr("%1. Low clearance over terrain: check the path").arg(text) : text;
}

QString TagGridItem::terrainUnavailableText() const
{
    if (!terrainUnavailable()) {
        return QString();
    }
    // Without terrain data the grid flies at its relative altitude above home
    const double plannedAmslM = _homeAmslM() + _params.altitudeM;
    if (!std::isfinite(plannedAmslM)) {
        return tr("Terrain data unavailable. Make sure the whole flight path clears terrain.");
    }
    return tr("Terrain data unavailable. Make sure the whole flight path clears terrain at %1 MSL.")
        .arg(verticalDistanceText(plannedAmslM));
}

double TagGridItem::lowestClearanceM(const QList<QGeoCoordinate>& path, const SegmentHeights& heights,
                                     const QList<QGeoCoordinate>& planned)
{
    if ((path.count() < 2) || (heights.count() != path.count() - 1) || (planned.count() < 2)) {
        return qQNaN();
    }
    QList<QPointF> profile;
    double distance = 0.0;
    for (qsizetype i = 0; i < planned.count(); i++) {
        if (!std::isfinite(planned[i].altitude())) {
            return qQNaN();
        }
        if (i > 0) {
            distance += planned[i - 1].distanceTo(planned[i]);
        }
        profile.append(QPointF(distance, planned[i].altitude()));
    }

    // The vehicle already has its clearance at the origin: the leg out counts only where it is lower than that
    const double originClearanceM =
        heights.first().isEmpty() ? std::numeric_limits<double>::infinity() : (profile.first().y() - heights[0][0]);
    double lowest = std::numeric_limits<double>::infinity();
    double start = 0.0;
    for (qsizetype i = 0; i < heights.count(); i++) {
        const double length = path[i].distanceTo(path[i + 1]);
        const QList<double>& segment = heights[i];
        for (qsizetype j = 0; j < segment.count(); j++) {
            const double along = (segment.count() > 1) ? (length * j / (segment.count() - 1)) : 0.0;
            const double clearance = tagGridPlannedAmslAt(profile, start + along) - segment[j];
            if ((i > 0) || (clearance < originClearanceM)) {
                lowest = std::min(lowest, clearance);
            }
        }
        start += length;
    }
    return std::isfinite(lowest) ? lowest : qQNaN();
}

double TagGridItem::_homeAmslM() const
{
    PlanMasterController* const planMasterController = _builder.planMasterController();
    if (!planMasterController) {
        return qQNaN();
    }
    const QGeoCoordinate home = planMasterController->missionController()->plannedHomePosition();
    return home.isValid() ? home.altitude() : qQNaN();
}

QList<QGeoCoordinate> TagGridItem::_plannedAmslPath()
{
    QList<QGeoCoordinate> planned;
    if (!_builder.ready()) {
        return planned;
    }
    QList<VisualMissionItem*> gridItems;
    for (VisualMissionItem* const item : std::initializer_list<VisualMissionItem*>{
             _builder.leadInItem(), this, _builder.leadOutItem(), _builder.returnItem()}) {
        if (item) {
            // A terrain-calculated altitude not yet known
            if (item->readyForSaveState() != VisualMissionItem::ReadyForSave) {
                return planned;
            }
            gridItems.append(item);
        }
    }

    const double homeAmslM = _homeAmslM();
    // The vehicle is hovering at the origin when the mission starts
    const double originAmslM =
        std::isfinite(_params.altitudeAmslM) ? _params.altitudeAmslM : (homeAmslM + _params.altitudeM);
    planned.append(QGeoCoordinate(_params.origin.latitude(), _params.origin.longitude(), originAmslM));
    QObject missionItemParent;
    QList<MissionItem*> missionItems;
    for (VisualMissionItem* const item : gridItems) {
        item->appendMissionItems(missionItems, &missionItemParent);
    }
    for (const MissionItem* const item : missionItems) {
        if (item->command() != MAV_CMD_NAV_WAYPOINT) {
            continue;
        }
        double amslM = qQNaN();
        if (item->frame() == MAV_FRAME_GLOBAL) {
            amslM = item->param7();
        } else if (item->frame() == MAV_FRAME_GLOBAL_RELATIVE_ALT) {
            amslM = homeAmslM + item->param7();
        }
        planned.append(QGeoCoordinate(item->param5(), item->param6(), amslM));
    }
    return planned;
}

void TagGridItem::_updateClearance()
{
    const double clearance = (_terrainAvailable && !_terrainChecking)
                                 ? lowestClearanceM(_terrainPath, _terrainHeights, _plannedAmslPath())
                                 : qQNaN();
    if ((clearance != _lowestClearanceM) && !(std::isnan(clearance) && std::isnan(_lowestClearanceM))) {
        _lowestClearanceM = clearance;
        emit terrainChanged();
    }
}

QString TagGridItem::logLine(const AutoGridSurvey::Params& params, int laneCount, int waypointCount,
                             const QString& summary, const QString& error)
{
    return QStringLiteral(
               "Tag Grid: origin %1, %2 heading %3 alt %4 width %5 depth %6 spacing %7 speed %8 side %9 "
               "turnaround %10 alternate %11 terrain %12 heightAboveGround %13 amsl %14 maxSpeed %15 "
               "lanes %16 waypoints %17 summary \"%18\" direction %19 error \"%20\"")
        .arg(params.origin.latitude(), 0, 'f', 7)
        .arg(params.origin.longitude(), 0, 'f', 7)
        .arg(params.headingDeg, 0, 'f', 2)
        .arg(params.altitudeM, 0, 'f', 1)
        .arg(params.widthM)
        .arg(params.depthM)
        .arg(params.spacingM)
        .arg(params.cruiseSpeedMS)
        .arg((params.startSide == AutoGridSurvey::StartSide::Left) ? QStringLiteral("Left") : QStringLiteral("Right"))
        .arg(params.turnaroundM)
        .arg(params.alternateTransects ? QStringLiteral("on") : QStringLiteral("off"))
        .arg(params.terrainFollow ? QStringLiteral("on") : QStringLiteral("off"))
        .arg(params.heightAboveGroundM, 0, 'f', 1)
        .arg(params.altitudeAmslM, 0, 'f', 1)
        .arg(params.maxSpeedMS)
        .arg(laneCount)
        .arg(waypointCount)
        .arg(summary)
        .arg(AutoGridSurvey::lanesAlong(params) ? QStringLiteral("Along") : QStringLiteral("Across"))
        .arg(error);
}

QString TagGridItem::verticalDistanceText(double meters)
{
    if (!std::isfinite(meters)) {
        return QString();
    }
    QString number = QString::number(FactMetaData::metersToAppSettingsVerticalDistanceUnits(meters).toDouble(), 'f', 0);
    if (number == QStringLiteral("-0")) {
        number = QStringLiteral("0");
    }
    return QStringLiteral("%1 %2").arg(number, FactMetaData::appSettingsVerticalDistanceUnitsString());
}

void TagGridItem::_rebuild()
{
    if (!_created || _updatingFacts) {
        return;
    }

    _params.laneDirection = (_laneDirectionFact.rawValue().toUInt() == CustomSettings::GridLanesAcross)
                                ? AutoGridSurvey::LaneDirection::Across
                                : AutoGridSurvey::LaneDirection::Along;
    _params.widthM = _widthFact.rawValue().toDouble();
    _params.depthM = _depthFact.rawValue().toDouble();
    _params.spacingM = _laneSpacingFact.rawValue().toDouble();
    _params.cruiseSpeedMS = _cruiseSpeedFact.rawValue().toDouble();
    _params.startSide = (_startSideFact.rawValue().toUInt() == CustomSettings::GridStartRight)
                            ? AutoGridSurvey::StartSide::Right
                            : AutoGridSurvey::StartSide::Left;
    _params.terrainFollow = _terrainFollowFact.rawValue().toBool();
    _params.heightAboveGroundM = _heightAboveGroundFact.rawValue().toDouble();

    AutoGridSurvey::snapLaneSpan(_params, {.widthMin = _widthFact.rawMin().toDouble(),
                                           .widthMax = _widthFact.rawMax().toDouble(),
                                           .depthMin = _depthFact.rawMin().toDouble(),
                                           .depthMax = _depthFact.rawMax().toDouble()});
    _updatingFacts = true;
    _widthFact.setRawValue(_params.widthM);
    _depthFact.setRawValue(_params.depthM);
    _updatingFacts = false;

    _builder.build(_params);
    for (SimpleMissionItem* const item : {_builder.leadInItem(), _builder.leadOutItem(), _builder.returnItem()}) {
        if (item) {
            connect(item, &VisualMissionItem::readyForSaveStateChanged, this, &TagGridItem::_updateClearance);
        }
    }
    qCDebug(CustomPluginLog).noquote() << logLine(_params, laneCount(), _builder.waypointCount(), summary(),
                                                  _builder.error());
    emit gridChanged();
    _queryTerrain();
}

void TagGridItem::_queryTerrain()
{
    const int queryId = ++_terrainQueryId;
    _terrainTimer.stop();
    _terrainChecking = false;
    _terrainPath.clear();
    _terrainHeights.clear();
    _lowestClearanceM = qQNaN();
    for (const QVariant& point : _builder.flightPath()) {
        _terrainPath.append(point.value<QGeoCoordinate>());
    }
    // A grid which failed before it had a path: nothing new to ask, and availability stays as it was
    if ((_terrainPath.count() < 2) || !_terrainQuery) {
        emit terrainChanged();
        return;
    }
    _terrainChecking = true;
    _terrainTimer.start(_terrainTimeoutMsecs);
    emit terrainChanged();
    _terrainQuery(_terrainPath, [this, queryId](bool success, const SegmentHeights& heights) {
        _terrainQueryAnswered(queryId, success, heights);
    });
}

void TagGridItem::_terrainTimedOut()
{
    _terrainQueryAnswered(_terrainQueryId, false, SegmentHeights());
}

void TagGridItem::_terrainQueryAnswered(int queryId, bool success, const SegmentHeights& heights)
{
    // An answer for an earlier grid is stale. One for this grid still counts after the timeout: the box was greyed out
    // for the wait, and is offered once the heights arrive.
    if (queryId != _terrainQueryId) {
        return;
    }
    _terrainTimer.stop();
    _terrainChecking = false;
    _terrainAnswered = true;
    _terrainAvailable = success;
    _terrainHeights = success ? heights : SegmentHeights();

    // Once per grid: the vehicle's real height above the ground at the origin, the path's first point
    if (success && !std::isfinite(_heightAboveGroundFact.rawValue().toDouble())) {
        const double originTerrainAmslM =
            (!heights.isEmpty() && !heights.first().isEmpty()) ? heights.first().first() : qQNaN();
        if (std::isfinite(_params.altitudeAmslM) && std::isfinite(originTerrainAmslM)) {
            // Without terrain following the height isn't flown, so the grid needn't be rebuilt
            _updatingFacts = !_params.terrainFollow;
            _heightAboveGroundFact.setRawValue(std::round(_params.altitudeAmslM - originTerrainAmslM));
            _updatingFacts = false;
            _params.heightAboveGroundM = _heightAboveGroundFact.rawValue().toDouble();
        }
    }
    _updateClearance();
    emit terrainChanged();

    // Terrain following can't be flown without terrain data, and a greyed-out box couldn't be unticked
    if (!success && _params.terrainFollow) {
        _terrainFollowFact.setRawValue(false);
    }
}
