#include "TagGridItem.h"

#include "CustomSettings.h"
#include "FactMetaData.h"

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

    _terrainFollowFact.setRawValue(false);
    FactMetaData* const heightMetaData = _heightAboveGroundFact.metaData();
    heightMetaData->setRawUnits(QStringLiteral("m"));
    heightMetaData->setDecimalPlaces(0);
    heightMetaData->setRawMin(AutoGridSurvey::MIN_GRID_ALTITUDE_M);
    // The editor's slider stops at the usual 120 m legal ceiling; a greater height can still be typed
    heightMetaData->setRawUserMax(120.0);

    for (Fact* fact : {&_laneDirectionFact, &_widthFact, &_depthFact, &_laneSpacingFact, &_cruiseSpeedFact,
                       &_startSideFact, &_terrainFollowFact, &_heightAboveGroundFact}) {
        connect(fact, &Fact::rawValueChanged, this, &TagGridItem::_rebuild);
    }
}

void TagGridItem::createGrid(const AutoGridSurvey::Params& params)
{
    _params = params;
    _created = true;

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
    // The vehicle's height above home stands in for its height above the ground below it
    _heightAboveGroundFact.setRawValue(params.terrainFollow ? params.heightAboveGroundM : params.altitudeM);
    _updatingFacts = false;

    _rebuild();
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
}
