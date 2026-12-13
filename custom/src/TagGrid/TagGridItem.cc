#include "TagGridItem.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include <QtCore/QJsonArray>
#include <QtCore/QPointF>
#include <QtCore/QtNumeric>

#include "CameraCalc.h"
#include "CustomLoggingCategory.h"
#include "CustomSettings.h"
#include "FactMetaData.h"
#include "MissionController.h"
#include "MissionItem.h"
#include "MissionSettingsItem.h"
#include "PlanMasterController.h"
#include "QGCMAVLink.h"
#include "QGroundControlQmlGlobal.h"
#include "QmlObjectListModel.h"
#include "SettingsManager.h"
#include "SimpleMissionItem.h"
#include "SpeedSection.h"
#include "TerrainQuery.h"
#include "UnitsSettings.h"
#include "Vehicle.h"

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
    : TransectStyleComplexItem(masterController, flyView, QString::fromLatin1(settingsGroup))
    , _settings(settings)
    , _laneDirectionFact(0, QStringLiteral("laneDirection"), FactMetaData::valueTypeUint32, this)
    , _widthFact(0, QStringLiteral("width"), FactMetaData::valueTypeDouble, this)
    , _depthFact(0, QStringLiteral("depth"), FactMetaData::valueTypeDouble, this)
    , _laneSpacingFact(0, QStringLiteral("laneSpacing"), FactMetaData::valueTypeDouble, this)
    , _cruiseSpeedFact(0, QStringLiteral("cruiseSpeed"), FactMetaData::valueTypeDouble, this)
    , _startSideFact(0, QStringLiteral("startSide"), FactMetaData::valueTypeUint32, this)
    , _terrainFollowFact(0, QStringLiteral("terrainFollow"), FactMetaData::valueTypeBool, this)
    , _heightAboveGroundFact(0, QStringLiteral("heightAboveGround"), FactMetaData::valueTypeDouble, this)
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
    heightMetaData->setRawUnits(QStringLiteral("vertical m"));
    heightMetaData->setDecimalPlaces(0);
    heightMetaData->setRawMin(TagGridPath::MIN_GRID_ALTITUDE_M);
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

    // Terrain-calculated altitudes arrive after the grid is laid out, and relative ones move with home
    connect(this, &VisualMissionItem::lastSequenceNumberChanged, this, &TagGridItem::_updateTerrainWaypointEstimate);
    connect(this, &VisualMissionItem::readyForSaveStateChanged, this, &TagGridItem::_updateTerrainWaypointEstimate);
    connect(this, &VisualMissionItem::readyForSaveStateChanged, this, &TagGridItem::_updateClearance);
    connect(_missionController, &MissionController::plannedHomePositionChanged, this, [this]() {
        _updateClearance();
        emit _updateFlightPathSegmentsSignal();
        if (terrainUnavailable()) {
            emit terrainChanged();
        }
    });
    connect(_missionController, &MissionController::_recalcFlightPathSegmentsSignal, this, [this]() {
        if (_created) {
            _recalcComplexDistance();
            emit _updateFlightPathSegmentsSignal();
            emit outboundPathChanged();
        }
    });
    connect(this, &TagGridItem::gridChanged, this, &TagGridItem::outboundPathChanged);

    // The editor's text follows a change of the app's vertical unit
    Fact* const verticalUnits = SettingsManager::instance()->unitsSettings()->verticalDistanceUnits();
    connect(verticalUnits, &Fact::rawValueChanged, this, &TagGridItem::gridChanged);
    connect(verticalUnits, &Fact::rawValueChanged, this, &TagGridItem::terrainChanged);

    // An altitude set from outside the editor: a mission offset, or the plan's default altitude
    connect(cameraCalc()->distanceToSurface(), &Fact::rawValueChanged, this, [this](const QVariant& value) {
        if (!_created || _applyingTransectOptions) {
            return;
        }

        const double altitudeM = value.toDouble();
        if (_params.terrainFollow) {
            _heightAboveGroundFact.setRawValue(altitudeM);
        } else if (_params.altitudeM != altitudeM) {
            _params.altitudeM = altitudeM;
            _rebuild();
        }
    });

    MissionSettingsItem* const settingsItem = _missionController->visualItems()->value<MissionSettingsItem*>(0);
    if (settingsItem) {
        SpeedSection* const speedSection = settingsItem->speedSection();
        connect(speedSection->flightSpeed(), &Fact::rawValueChanged, this, [this](const QVariant& value) {
            if (_created && !_updatingFacts) {
                _cruiseSpeedFact.setRawValue(value);
            }
        });
        connect(speedSection, &SpeedSection::specifyFlightSpeedChanged, this, [this, speedSection](bool enabled) {
            if (_created && !enabled) {
                speedSection->setSpecifyFlightSpeed(true);
            }
        });
    }
}

void TagGridItem::createGrid(const TagGridPath::Params& params)
{
    _params = params;
    _startPosition = QGeoCoordinate(params.origin.latitude(), params.origin.longitude());
    _created = true;
    // QGC starts every new complex item in wizard mode, which can't be uploaded
    setWizardMode(false);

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
    _laneDirectionFact.setRawValue(TagGridPath::lanesAlong(params) ? CustomSettings::GridLanesAlong
                                                                   : CustomSettings::GridLanesAcross);
    _widthFact.setRawValue(params.widthM);
    _depthFact.setRawValue(params.depthM);
    _laneSpacingFact.setRawValue(params.spacingM);
    _cruiseSpeedFact.setRawValue(params.cruiseSpeedMS);
    _startSideFact.setRawValue((params.startSide == TagGridPath::StartSide::Right) ? CustomSettings::GridStartRight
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
    if (!_ready()) {
        return QString();
    }
    const QString altitude = _params.terrainFollow
                                 ? tr("%1 above terrain").arg(verticalDistanceText(_params.heightAboveGroundM))
                                 : tr("alt %1").arg(verticalDistanceText(_params.altitudeM));
    return tr("%1 lanes, about %2 min, %3").arg(laneCount()).arg(QString::number(estimatedMinutes(), 'f', 1), altitude);
}

bool TagGridItem::terrainFollowAvailable() const
{
    return !_terrainChecking && _terrainAvailable && std::isfinite(_heightAboveGroundFact.rawValue().toDouble());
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
    if (!terrainUnavailable() || _params.terrainFollow) {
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

QGeoCoordinate TagGridItem::_flightPathStart() const
{
    if (!_created || !_entryCoordinate.isValid()) {
        return {};
    }
    QmlObjectListModel* const items = _missionController->visualItems();
    const int gridIndex = items->indexOf(this);
    if (gridIndex < 1) {
        return {};
    }
    for (int i = 1; i < gridIndex; ++i) {
        VisualMissionItem* const item = items->value<VisualMissionItem*>(i);
        const auto* const simpleItem = qobject_cast<const SimpleMissionItem*>(item);
        if ((item->specifiesCoordinate() && !item->isStandaloneCoordinate()) ||
            (simpleItem && simpleItem->mavCommand() == MAV_CMD_NAV_RETURN_TO_LAUNCH)) {
            return {};
        }
    }
    const double altitude =
        std::isfinite(_params.altitudeAmslM) ? _params.altitudeAmslM : _homeAmslM() + _params.altitudeM;
    return QGeoCoordinate(_startPosition.latitude(), _startPosition.longitude(), altitude);
}

QVariantList TagGridItem::outboundPath() const
{
    const QGeoCoordinate start = _flightPathStart();
    return start.isValid() ? QVariantList{QVariant::fromValue(start), QVariant::fromValue(_entryCoordinate)}
                           : QVariantList{};
}

double TagGridItem::profileEntryDistance() const
{
    const QGeoCoordinate start = _flightPathStart();
    return start.isValid() ? start.distanceTo(_entryCoordinate) : 0.0;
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
    const QGeoCoordinate home = _missionController->plannedHomePosition();
    return home.isValid() ? home.altitude() : qQNaN();
}

QList<QGeoCoordinate> TagGridItem::_plannedAmslPath()
{
    QList<QGeoCoordinate> planned;
    // Not ready: a terrain-calculated altitude not yet known
    if (!_ready() || (readyForSaveState() != VisualMissionItem::ReadyForSave)) {
        return planned;
    }

    const double homeAmslM = _homeAmslM();
    // The vehicle is hovering at the origin when the mission starts
    const double originAmslM =
        std::isfinite(_params.altitudeAmslM) ? _params.altitudeAmslM : (homeAmslM + _params.altitudeM);
    planned.append(QGeoCoordinate(_startPosition.latitude(), _startPosition.longitude(), originAmslM));
    QObject missionItemParent;
    QList<MissionItem*> missionItems;
    appendMissionItems(missionItems, &missionItemParent);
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

QString TagGridItem::logLine(const TagGridPath::Params& params, int laneCount, int waypointCount,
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
        .arg((params.startSide == TagGridPath::StartSide::Left) ? QStringLiteral("Left") : QStringLiteral("Right"))
        .arg(params.turnaroundM)
        .arg(params.alternateTransects ? QStringLiteral("on") : QStringLiteral("off"))
        .arg(params.terrainFollow ? QStringLiteral("on") : QStringLiteral("off"))
        .arg(params.heightAboveGroundM, 0, 'f', 1)
        .arg(params.altitudeAmslM, 0, 'f', 1)
        .arg(params.maxSpeedMS)
        .arg(laneCount)
        .arg(waypointCount)
        .arg(summary)
        .arg(TagGridPath::lanesAlong(params) ? QStringLiteral("Along") : QStringLiteral("Across"))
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
                                ? TagGridPath::LaneDirection::Across
                                : TagGridPath::LaneDirection::Along;
    _params.widthM = _widthFact.rawValue().toDouble();
    _params.depthM = _depthFact.rawValue().toDouble();
    _params.spacingM = _laneSpacingFact.rawValue().toDouble();
    _params.cruiseSpeedMS = _cruiseSpeedFact.rawValue().toDouble();
    _params.startSide = (_startSideFact.rawValue().toUInt() == CustomSettings::GridStartRight)
                            ? TagGridPath::StartSide::Right
                            : TagGridPath::StartSide::Left;
    _params.terrainFollow = _terrainFollowFact.rawValue().toBool();
    _params.heightAboveGroundM = _heightAboveGroundFact.rawValue().toDouble();

    TagGridPath::snapLaneSpan(_params, {.widthMin = _widthFact.rawMin().toDouble(),
                                        .widthMax = _widthFact.rawMax().toDouble(),
                                        .depthMin = _depthFact.rawMin().toDouble(),
                                        .depthMax = _depthFact.rawMax().toDouble()});
    _updatingFacts = true;
    _widthFact.setRawValue(_params.widthM);
    _depthFact.setRawValue(_params.depthM);
    _updatingFacts = false;

    _layOut();
    qCDebug(CustomPluginLog).noquote() << logLine(_params, _laneCount, _waypointCount, summary(), _error);
    emit gridChanged();
    _queryTerrain();
}

void TagGridItem::_layOut()
{
    _layingOut = true;
    _flightPath.clear();
    _laneCount = 0;
    _waypointCount = 0;
    _estimatedTimeS = qQNaN();

    _error = TagGridPath::validate(_params);
    if (_error.isEmpty() && !_controllerVehicle->multiRotor()) {
        _error = tr("The tag grid needs a multirotor.");
    }
    if (_error.isEmpty() && (_missionController->visualItems()->indexOf(this) < 0)) {
        // The plan was replaced while this grid still had a pending change (QGC keeps discarded items alive briefly
        // for the view): never touch the replacement plan
        _error = tr("Internal error: the grid is no longer in the plan.");
    }
    _lanes = _error.isEmpty() ? TagGridPath::flightLanes(_params) : QList<TagGridPath::Lane>();
    _applyTransectOptions();

    if (_error.isEmpty()) {
        _flightPath.append(_startPosition);
        for (const TagGridPath::Lane& lane : std::as_const(_lanes)) {
            for (const TagGridPath::Point& point : lane) {
                _flightPath.append(point.coordinate);
            }
        }
        _laneCount = static_cast<int>(_lanes.count());
        _waypointCount = static_cast<int>(_flightPath.count()) - 1;
        if (_checkTimeLimit() && !_params.terrainFollow) {
            _applyMissionSpeed();
        }
    }
    _layingOut = false;
}

void TagGridItem::_applyTransectOptions()
{
    // One rebuild of the transects at the end, not one for each option
    _ignoreRecalc = true;
    _applyingTransectOptions = true;
    CameraCalc* const calc = cameraCalc();
    if (!calc->isManualCamera()) {
        calc->setCameraBrand(CameraCalc::xlatManualCameraName());
    }
    if (_error.isEmpty() && !calc->isManualCamera()) {
        _error = tr("Internal error: the grid's camera could not be set to manual.");
        _lanes.clear();
    }
    // Also for a grid which can't be laid out: an altitude set from outside the editor is read against these
    const double altitudeM = TagGridPath::flightAltitudeM(_params);
    if (calc->isManualCamera() && std::isfinite(altitudeM)) {
        calc->valueSetIsDistance()->setRawValue(true);
        calc->distanceToSurface()->setRawValue(altitudeM);
        calc->setDistanceMode(_params.terrainFollow ? QGroundControlQmlGlobal::AltitudeFrameCalcAboveTerrain
                                                    : QGroundControlQmlGlobal::AltitudeFrameRelative);
    }
    if (_error.isEmpty()) {
        calc->adjustedFootprintFrontal()->setRawValue(0.0);  // No camera triggering
        calc->adjustedFootprintSide()->setRawValue(_params.spacingM);
        hoverAndCapture()->setRawValue(false);
        refly90Degrees()->setRawValue(false);
        cameraTriggerInTurnAround()->setRawValue(true);
        turnAroundDistance()->setRawValue(_params.turnaroundM);
        _surveyAreaPolygon.setPath(TagGridPath::cellPolygon(_params));
    } else {
        _surveyAreaPolygon.clear();
    }
    _applyingTransectOptions = false;
    _ignoreRecalc = false;
    _rebuildTransects();
}

void TagGridItem::_rebuildTransectsPhase1()
{
    for (const TagGridPath::Lane& lane : std::as_const(_lanes)) {
        QList<CoordInfo_t> transect;
        for (const TagGridPath::Point& point : lane) {
            CoordType coordType = CoordTypeInterior;
            switch (point.type) {
                case TagGridPath::PointType::Turnaround:
                    coordType = CoordTypeTurnaround;
                    break;
                case TagGridPath::PointType::LaneStart:
                    coordType = CoordTypeSurveyEntry;
                    break;
                case TagGridPath::PointType::LaneEnd:
                    coordType = CoordTypeSurveyExit;
                    break;
                case TagGridPath::PointType::LeadIn:
                case TagGridPath::PointType::LeadOut:
                case TagGridPath::PointType::Return:
                    break;
            }
            transect.append({point.coordinate, coordType});
        }
        _transects.append(transect);
    }
}

void TagGridItem::_recalcCameraShots()
{
    _setCameraShots(0);
}

void TagGridItem::_updateTerrainWaypointEstimate()
{
    if (_layingOut || !_ready() || !_params.terrainFollow || (readyForSaveState() != VisualMissionItem::ReadyForSave)) {
        return;
    }

    QObject missionItemParent;
    QList<MissionItem*> missionItems;
    appendMissionItems(missionItems, &missionItemParent);
    const int waypointCount =
        static_cast<int>(std::count_if(missionItems.cbegin(), missionItems.cend(), [](const MissionItem* item) {
            return item->command() == MAV_CMD_NAV_WAYPOINT;
        }));
    if (waypointCount == _waypointCount) {
        _applyMissionSpeed();
        return;
    }

    _waypointCount = waypointCount;
    if (_checkTimeLimit()) {
        _applyMissionSpeed();
    }
    emit gridChanged();
}

bool TagGridItem::_checkTimeLimit()
{
    _estimatedTimeS = TagGridPath::estimatedTimeS(_flightPath, _params.cruiseSpeedMS, _waypointCount);
    if (_estimatedTimeS <= TagGridPath::MAX_GRID_TIME_S) {
        return true;
    }
    _fail(tr("Grid would take about %1 min (limit %2 min). Reduce the size or increase the lane spacing.")
              .arg(std::ceil(_estimatedTimeS / 60.0))
              .arg(TagGridPath::MAX_GRID_TIME_S / 60.0));
    return false;
}

void TagGridItem::_applyMissionSpeed()
{
    QmlObjectListModel* const visualItems = _missionController->visualItems();
    MissionSettingsItem* const settingsItem = visualItems->value<MissionSettingsItem*>(0);
    if (!settingsItem || (visualItems->indexOf(this) < 0)) {
        return;
    }
    settingsItem->speedSection()->setSpecifyFlightSpeed(true);
    settingsItem->speedSection()->flightSpeed()->setRawValue(_params.cruiseSpeedMS);
}

void TagGridItem::_fail(const QString& error)
{
    qCDebug(CustomPluginLog) << "Tag grid can't be flown:" << error;
    _error = error;
    _lanes.clear();
    _ignoreRecalc = true;
    _surveyAreaPolygon.clear();
    _ignoreRecalc = false;
    _rebuildTransects();
}

void TagGridItem::setCoordinate(const QGeoCoordinate& coordinate)
{
    if (!_created || !coordinate.isValid() || !_entryCoordinate.isValid()) {
        return;
    }
    const QGeoCoordinate origin = _params.origin.atDistanceAndAzimuth(_entryCoordinate.distanceTo(coordinate),
                                                                      _entryCoordinate.azimuthTo(coordinate));
    _params.origin = QGeoCoordinate(origin.latitude(), origin.longitude());
    _rebuild();
}

void TagGridItem::save(QJsonArray& planItems)
{
    // As plain waypoints, which reload flying this path whatever QGC recalculates on load. A Survey would lay its
    // own lanes out again, without the lead-in, lead-out and return waypoint.
    QObject missionItemParent;
    QList<MissionItem*> missionItems;
    appendMissionItems(missionItems, &missionItemParent);
    for (const MissionItem* const missionItem : std::as_const(missionItems)) {
        SimpleMissionItem waypoint(_masterController, false /* flyView */, *missionItem);
        waypoint.save(planItems);
    }
}

bool TagGridItem::load(const QJsonObject& /*complexObject*/, int /*sequenceNumber*/, QString& errorString)
{
    errorString = tr("A tag grid can't be loaded from a plan file.");
    return false;
}

VisualMissionItem::ReadyForSaveState TagGridItem::readyForSaveState() const
{
    const ReadyForSaveState state = TransectStyleComplexItem::readyForSaveState();
    if (state != ReadyForSave) {
        return state;
    }
    return _params.terrainFollow && (_terrainChecking || !_terrainAvailable) ? NotReadyForSaveTerrain : ReadyForSave;
}

void TagGridItem::_queryTerrain()
{
    const int queryId = ++_terrainQueryId;
    _terrainTimer.stop();
    _terrainChecking = false;
    _terrainPath.clear();
    _terrainHeights.clear();
    _lowestClearanceM = qQNaN();
    _terrainPath = _flightPath;
    // A grid which failed before it had a path: nothing new to ask, and availability stays as it was
    if ((_terrainPath.count() < 2) || !_terrainQuery) {
        emit terrainChanged();
        return;
    }
    _terrainChecking = true;
    _terrainTimer.start(_terrainTimeoutMsecs);
    emit terrainChanged();
    emit readyForSaveStateChanged();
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
    // An answer for an earlier grid is stale; a late answer for this grid still counts.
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
    emit readyForSaveStateChanged();
}
