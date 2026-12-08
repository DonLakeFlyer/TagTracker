#include "TagGridItem.h"

#include <cmath>

#include <QtCore/QtNumeric>

#include "CustomSettings.h"
#include "FactMetaData.h"
#include "TerrainQuery.h"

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
    emit terrainChanged();

    // Terrain following can't be flown without terrain data, and a greyed-out box couldn't be unticked
    if (!success && _params.terrainFollow) {
        _terrainFollowFact.setRawValue(false);
    }
}
