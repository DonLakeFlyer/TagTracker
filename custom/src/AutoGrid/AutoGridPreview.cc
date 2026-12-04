#include "AutoGridPreview.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <QtCore/QtNumeric>

#include "Fact.h"
#include "FactMetaData.h"
#include "MissionController.h"
#include "MissionItem.h"
#include "PlanMasterController.h"
#include "QGCMAVLink.h"
#include "SettingsManager.h"
#include "TerrainQuery.h"
#include "UnitsSettings.h"

namespace {

// Lane count tolerance, so 100 / 20 is never 4.999…
constexpr double PREVIEW_LANE_EPS = 1e-9;

// The speed reference shown next to every speed: 1 mph = 1609.344 m per hour
constexpr double PREVIEW_MS_TO_MPH = 3600.0 / 1609.344;

/// `value` to at most `decimals` decimals, without a trailing ".0" ("-0" shown as "0")
QString previewNumber(double value, int decimals)
{
    QString text = QString::number(value, 'f', decimals);
    if (decimals > 0) {
        while (text.endsWith(QLatin1Char('0'))) {
            text.chop(1);
        }
        if (text.endsWith(QLatin1Char('.'))) {
            text.chop(1);
        }
    }
    return (text == QStringLiteral("-0")) ? QStringLiteral("0") : text;
}

/// Metres to 0.1 m, anything else (feet) whole
int previewDistanceDecimals(const QString& unit)
{
    return (unit == QStringLiteral("m")) ? 1 : 0;
}

QString previewHorizontalNumber(double meters)
{
    const QString unit = FactMetaData::appSettingsHorizontalDistanceUnitsString();
    return previewNumber(FactMetaData::metersToAppSettingsHorizontalDistanceUnits(meters).toDouble(),
                         previewDistanceDecimals(unit));
}

QString previewVerticalNumber(double meters)
{
    return previewNumber(FactMetaData::metersToAppSettingsVerticalDistanceUnits(meters).toDouble(), 0);
}

/// The planned AMSL altitude `distance` along a path of (distance, altitude) points, linear between them
double previewPlannedAmslAt(const QList<QPointF>& profile, double distance)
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

AutoGridPreview::AutoGridPreview(QObject* parent)
    : QObject(parent)
{
    // QGC's own terrain query for a path: the one Survey uses for terrain following
    _terrainCheck = [this](const QList<QGeoCoordinate>& path, std::function<void(bool, const SegmentHeights&)> done) {
        auto query = new TerrainPolyPathQuery(true /* autoDelete */);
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

    _terrainCheckTimer.setSingleShot(true);
    connect(&_terrainCheckTimer, &QTimer::timeout, this,
            [this]() { _terrainChecked(_terrainCheckId, false, SegmentHeights()); });
}

AutoGridPreview::~AutoGridPreview() = default;

void AutoGridPreview::_watchUnitsSettings()
{
    UnitsSettings* const units = SettingsManager::instance()->unitsSettings();
    for (Fact* const fact : {units->horizontalDistanceUnits(), units->verticalDistanceUnits(), units->speedUnits()}) {
        connect(fact, &Fact::rawValueChanged, this, &AutoGridPreview::changed, Qt::UniqueConnection);
    }
}

QString AutoGridPreview::horizontalDistanceText(double meters)
{
    if (!std::isfinite(meters)) {
        return QString();
    }
    return QStringLiteral("%1 %2").arg(previewHorizontalNumber(meters),
                                       FactMetaData::appSettingsHorizontalDistanceUnitsString());
}

QString AutoGridPreview::verticalDistanceText(double meters)
{
    if (!std::isfinite(meters)) {
        return QString();
    }
    return QStringLiteral("%1 %2").arg(previewVerticalNumber(meters),
                                       FactMetaData::appSettingsVerticalDistanceUnitsString());
}

QString AutoGridPreview::speedDisplayText(double metersPerSecond)
{
    if (!std::isfinite(metersPerSecond)) {
        return QString();
    }
    const QString unit = FactMetaData::appSettingsSpeedUnitsString();
    const double converted = FactMetaData::metersSecondToAppSettingsSpeedUnits(metersPerSecond).toDouble();
    const QString text = QStringLiteral("%1 %2").arg(QString::number(converted, 'f', 1), unit);
    if (unit == QStringLiteral("mph")) {
        return text;
    }
    return tr("%1 (%2 mph)").arg(text, previewNumber(metersPerSecond * PREVIEW_MS_TO_MPH, 0));
}

QString AutoGridPreview::summaryText(const AutoGridSurvey::Params& params, double estimatedTimeS)
{
    const QString altitude = verticalDistanceText(AutoGridSurvey::flightAltitudeM(params));
    return tr("%1×%2 %3, %4 lanes, ~%5 min, %6")
        .arg(previewHorizontalNumber(params.widthM), previewHorizontalNumber(params.depthM),
             FactMetaData::appSettingsHorizontalDistanceUnitsString(), horizontalDistanceText(params.spacingM),
             QString::number(estimatedTimeS / 60.0, 'f', 1),
             params.terrainFollow ? tr("alt %1 above terrain").arg(altitude) : tr("alt %1").arg(altitude));
}

QString AutoGridPreview::summary() const
{
    if (!valid() || !std::isfinite(_builder->estimatedTimeS())) {
        return QString();
    }
    return summaryText(_params, _builder->estimatedTimeS());
}

QString AutoGridPreview::widthText() const
{
    if (!lanesAlong()) {
        return horizontalDistanceText(_params.widthM);
    }
    return tr("%1 (%2 lanes)").arg(horizontalDistanceText(_params.widthM)).arg(laneCount());
}

QString AutoGridPreview::depthText() const
{
    if (lanesAlong()) {
        return horizontalDistanceText(_params.depthM);
    }
    return tr("%1 (%2 lanes)").arg(horizontalDistanceText(_params.depthM)).arg(laneCount());
}

QString AutoGridPreview::clearanceText() const
{
    if (!terrainAvailable() || terrainChecking()) {
        return QString();
    }
    if (!std::isfinite(_params.altitudeAmslM)) {
        return tr("Lowest clearance unknown: the vehicle's altitude above sea level isn't known.");
    }
    // Not yet known (a terrain-following plan waiting for its heights), or no plan to fly
    if (!std::isfinite(_lowestClearanceM)) {
        return QString();
    }
    // Rounded down: never shown higher than it is
    const double clearance =
        std::floor(FactMetaData::metersToAppSettingsVerticalDistanceUnits(_lowestClearanceM).toDouble());
    const QString text = tr("Lowest clearance %1 %2")
                             .arg(previewNumber(clearance, 0), FactMetaData::appSettingsVerticalDistanceUnitsString());
    return clearanceLow() ? tr("%1. Low clearance over terrain: check the path").arg(text) : text;
}

QString AutoGridPreview::terrainUnavailableText() const
{
    if (!terrainUnavailable()) {
        return QString();
    }
    // Without terrain following the grid flies at the tap's altitude: home AMSL + the relative altitude
    if (!std::isfinite(_params.altitudeAmslM)) {
        return tr("Terrain data unavailable. Make sure the whole flight path clears terrain.");
    }
    return tr("Terrain data unavailable. Make sure the whole flight path clears terrain at %1 MSL.")
        .arg(verticalDistanceText(_params.altitudeAmslM));
}

double AutoGridPreview::lowestClearanceM(const QList<QGeoCoordinate>& path, const SegmentHeights& heights,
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

    double lowest = std::numeric_limits<double>::infinity();
    double start = 0.0;
    for (qsizetype i = 0; i < heights.count(); i++) {
        const double length = path[i].distanceTo(path[i + 1]);
        const QList<double>& segment = heights[i];
        for (qsizetype j = 0; j < segment.count(); j++) {
            const double along = (segment.count() > 1) ? (length * j / (segment.count() - 1)) : 0.0;
            lowest = std::min(lowest, previewPlannedAmslAt(profile, start + along) - segment[j]);
        }
        start += length;
    }
    return std::isfinite(lowest) ? lowest : qQNaN();
}

QList<QGeoCoordinate> AutoGridPreview::_plannedAmslPath() const
{
    QList<QGeoCoordinate> planned;
    if (!valid() || !std::isfinite(_params.altitudeAmslM)) {
        return planned;
    }
    planned.append(QGeoCoordinate(_params.origin.latitude(), _params.origin.longitude(), _params.altitudeAmslM));
    // Relative altitudes are above home: the vehicle's AMSL altitude at the tap minus its relative altitude
    const double homeAmslM = _params.altitudeAmslM - _params.altitudeM;
    QObject parent;
    for (const MissionItem* const item : _builder->planItems(&parent).mid(1)) {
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

void AutoGridPreview::_updateClearance()
{
    const double clearance = (_terrainAvailable && !_terrainChecking)
                                 ? lowestClearanceM(_terrainPath, _terrainHeights, _plannedAmslPath())
                                 : qQNaN();
    if ((clearance != _lowestClearanceM) && !(std::isnan(clearance) && std::isnan(_lowestClearanceM))) {
        _lowestClearanceM = clearance;
        emit changed();
    }
}

QString AutoGridPreview::heightWarning() const
{
    const QString meters = previewNumber(HEIGHT_SOFT_MAX_M, 0);
    if (FactMetaData::appSettingsVerticalDistanceUnitsString() == QStringLiteral("m")) {
        // The usual ceiling is 400 ft; 120 m is its rounded metric equivalent
        return tr("Above %1 m (400 ft): check the legal ceiling.").arg(meters);
    }
    return tr("Above %1 (%2 m): check the legal ceiling.").arg(verticalDistanceText(HEIGHT_SOFT_MAX_M), meters);
}

void AutoGridPreview::start(const AutoGridSurvey::Params& latched, const Limits& limits)
{
    _watchUnitsSettings();
    _stage = Stage::Editing;
    _params = latched;
    _params.terrainFollow = false;
    _params.heightAboveGroundM = qQNaN();
    _limits = limits;
    _terrainAvailable = false;
    _terrainAnswered = false;
    _snapLaneSpan();
    _rebuild();
}

bool AutoGridPreview::requestConfirm()
{
    if (!editing() || !valid()) {
        return false;
    }
    _stage = Stage::Confirming;
    emit changed();
    return true;
}

void AutoGridPreview::setConfirmed()
{
    if (active() && !confirmed()) {
        _stage = Stage::Confirmed;
        emit changed();
    }
}

void AutoGridPreview::clear()
{
    if (!active()) {
        return;
    }
    _stage = Stage::Idle;
    _terrainCheckId++;
    _terrainCheckTimer.stop();
    _terrainAvailable = false;
    _terrainAnswered = false;
    _terrainChecking = false;
    _terrainPath.clear();
    _terrainHeights.clear();
    _lowestClearanceM = qQNaN();
    _params = AutoGridSurvey::Params();
    _limits = Limits();
    std::unique_ptr<AutoGridSurveyBuilder> oldBuilder = std::move(_builder);
    _outline.clear();
    emit changed();
    _retireBuilder(std::move(oldBuilder));
}

void AutoGridPreview::adjustWidth(int steps)
{
    _adjust(_params.widthM, steps, lanesAlong() ? (2.0 * _params.spacingM) : WIDTH_STEP_M, widthMin(), widthMax());
}

void AutoGridPreview::adjustDepth(int steps)
{
    _adjust(_params.depthM, steps, lanesAlong() ? WIDTH_STEP_M : _params.spacingM, depthMin(), depthMax());
}

void AutoGridPreview::adjustSpacing(int steps)
{
    if (!editing()) {
        return;
    }
    const double spacing =
        std::clamp(_params.spacingM + (steps * SPACING_STEP_M), spacingMin(), std::max(spacingMin(), spacingMax()));
    if (spacing != _params.spacingM) {
        _params.spacingM = spacing;
        _snapLaneSpan();
        _rebuild();
    }
}

void AutoGridPreview::adjustSpeed(int steps)
{
    _adjust(_params.cruiseSpeedMS, steps, SPEED_STEP_MS, SPEED_MIN_MS, speedMax());
}

void AutoGridPreview::adjustHeightAboveGround(int steps)
{
    if (!_params.terrainFollow || !std::isfinite(_params.heightAboveGroundM)) {
        return;
    }
    _adjust(_params.heightAboveGroundM, steps, HEIGHT_STEP_M, heightMin(), std::numeric_limits<double>::max());
}

void AutoGridPreview::setTerrainFollow(bool terrainFollow)
{
    if (!editing() || (terrainFollow == _params.terrainFollow) || (terrainFollow && !_terrainAvailable)) {
        return;
    }
    _params.terrainFollow = terrainFollow;
    _rebuild();
}

void AutoGridPreview::setLanesAlong(bool lanesAlong)
{
    if (!editing() || (lanesAlong == this->lanesAlong())) {
        return;
    }
    _params.laneDirection = lanesAlong ? AutoGridSurvey::LaneDirection::Along : AutoGridSurvey::LaneDirection::Across;
    _snapLaneSpan();
    _rebuild();
}

void AutoGridPreview::_snapLaneSpan()
{
    if (_params.spacingM <= 0.0) {
        return;
    }
    if (lanesAlong()) {
        // The nearest odd number of spacings: an even lane count
        const double gaps = 2.0 * std::round((_params.widthM / _params.spacingM - 1.0) / 2.0) + 1.0;
        _params.widthM = std::clamp(gaps * _params.spacingM, widthMin(), std::max(widthMin(), widthMax()));
        return;
    }
    const double lanes = std::round(_params.depthM / _params.spacingM);
    _params.depthM = std::clamp(lanes * _params.spacingM, depthMin(), std::max(depthMin(), depthMax()));
}

void AutoGridPreview::_adjust(double& value, int steps, double step, double low, double high)
{
    // Only the editor changes the plan: the slider shows, and confirm flies, what was edited
    if (!editing()) {
        return;
    }
    const double adjusted = std::clamp(value + (steps * step), low, std::max(low, high));
    if (adjusted != value) {
        value = adjusted;
        _rebuild();
    }
}

void AutoGridPreview::setDetectionRunning(bool running)
{
    if (_detectionRunning != running) {
        _detectionRunning = running;
        emit changed();
    }
}

void AutoGridPreview::setTerrainCheck(TerrainCheck terrainCheck)
{
    _terrainCheck = std::move(terrainCheck);
}

bool AutoGridPreview::movedTooFar(const QGeoCoordinate& current) const
{
    if (!active() || !_params.origin.isValid() || !current.isValid()) {
        return true;
    }
    return _params.origin.distanceTo(current) > MAX_ORIGIN_MOVE_M;
}

QList<MissionItem*> AutoGridPreview::planItems(QObject* missionItemParent) const
{
    return valid() ? _builder->planItems(missionItemParent) : QList<MissionItem*>();
}

double AutoGridPreview::widthMin() const
{
    if (!lanesAlong() || (_params.spacingM <= 0.0)) {
        return _limits.widthMin;
    }
    double gaps = std::max(1.0, std::ceil(_limits.widthMin / _params.spacingM - PREVIEW_LANE_EPS));
    if (std::fmod(gaps, 2.0) == 0.0) {
        gaps += 1.0;
    }
    return gaps * _params.spacingM;
}

double AutoGridPreview::widthMax() const
{
    if (!lanesAlong() || (_params.spacingM <= 0.0)) {
        return _limits.widthMax;
    }
    double gaps = std::max(1.0, std::floor(_limits.widthMax / _params.spacingM + PREVIEW_LANE_EPS));
    if (std::fmod(gaps, 2.0) == 0.0) {
        gaps -= 1.0;
    }
    return gaps * _params.spacingM;
}

double AutoGridPreview::depthMin() const
{
    if (lanesAlong() || (_params.spacingM <= 0.0)) {
        return _limits.depthMin;
    }
    const double lanes = std::max(1.0, std::ceil(_limits.depthMin / _params.spacingM - PREVIEW_LANE_EPS));
    return lanes * _params.spacingM;
}

double AutoGridPreview::depthMax() const
{
    if (lanesAlong() || (_params.spacingM <= 0.0)) {
        return _limits.depthMax;
    }
    const double lanes = std::max(1.0, std::floor(_limits.depthMax / _params.spacingM + PREVIEW_LANE_EPS));
    return lanes * _params.spacingM;
}

double AutoGridPreview::speedMax() const
{
    return std::isfinite(_params.maxSpeedMS) ? _params.maxSpeedMS : DEFAULT_SPEED_MAX_MS;
}

MissionController* AutoGridPreview::missionController() const
{
    if (!active() || !_builder || !_builder->planMasterController()) {
        return nullptr;
    }
    return _builder->planMasterController()->missionController();
}

double AutoGridPreview::spacingMax() const
{
    const double spanMax = lanesAlong() ? _limits.widthMax : _limits.depthMax;
    return std::max(std::min(_limits.spacingMax, spanMax), _limits.spacingMin);
}

QString AutoGridPreview::error() const
{
    if (!active() || !_builder) {
        return QString();
    }
    return _builder->error();
}

QString AutoGridPreview::confirmMessage() const
{
    if (!active() || !_builder) {
        return QString();
    }
    if (building()) {
        return tr("Getting terrain heights for the grid…");
    }
    if (!valid()) {
        return tr("Can't start a grid: %1").arg(error());
    }

    QString message = tr("%1. The cell and the path back must be clear.").arg(summary());
    if (!_detectionRunning) {
        message += QStringLiteral("\n") + tr("Warning: detection is not running.");
    }
    return message;
}

void AutoGridPreview::_rebuild()
{
    std::unique_ptr<AutoGridSurveyBuilder> oldBuilder = std::move(_builder);
    _builder = std::make_unique<AutoGridSurveyBuilder>(_params, nullptr, _terrainTimeoutMsecs);
    connect(_builder.get(), &AutoGridSurveyBuilder::stateChanged, this, &AutoGridPreview::changed);
    // A terrain-following plan is ready only after its own terrain heights, possibly after the check's answer
    connect(_builder.get(), &AutoGridSurveyBuilder::stateChanged, this, &AutoGridPreview::_updateClearance);

    _outline.clear();
    if (_params.origin.isValid()) {
        // The polygon Survey was given (shifted to put its lanes on the rows), or the unshifted cell if none
        const QList<QGeoCoordinate> polygon =
            _builder->polygon().isEmpty() ? AutoGridSurvey::cellPolygon(_params) : _builder->polygon();
        for (const QGeoCoordinate& corner : polygon) {
            _outline.append(QVariant::fromValue(corner));
        }
        _outline.append(QVariant::fromValue(polygon.first()));
    }
    _checkTerrain();
    emit changed();
    _retireBuilder(std::move(oldBuilder));
}

void AutoGridPreview::_retireBuilder(std::unique_ptr<AutoGridSurveyBuilder> builder)
{
    // QGC's terrain profile keeps a raw MissionController pointer: QML swaps it out on changed(), before this runs
    if (builder) {
        disconnect(builder.get(), nullptr, this, nullptr);
        builder.release()->deleteLater();
    }
}

void AutoGridPreview::_checkTerrain()
{
    const int checkId = ++_terrainCheckId;
    _terrainCheckTimer.stop();
    _terrainChecking = false;
    _terrainHeights.clear();
    _terrainPath.clear();
    _lowestClearanceM = qQNaN();
    for (const QVariant& point : _builder->flightPath()) {
        _terrainPath.append(point.value<QGeoCoordinate>());
    }
    // A grid that failed validation has no path: nothing new to check, and terrain availability stays as it was
    if ((_terrainPath.count() < 2) || !_terrainCheck) {
        return;
    }
    _terrainChecking = true;
    _terrainCheckTimer.start(_terrainTimeoutMsecs);
    _terrainCheck(_terrainPath, [this, checkId](bool available, const SegmentHeights& heights) {
        _terrainChecked(checkId, available, heights);
    });
}

void AutoGridPreview::_terrainChecked(int checkId, bool available, const SegmentHeights& heights)
{
    // A newer grid (an edit) or a cleared preview makes this answer stale, and only the first answer (or the
    // timeout) counts
    if ((checkId != _terrainCheckId) || !active() || !_terrainChecking) {
        return;
    }
    _terrainCheckTimer.stop();
    _terrainChecking = false;
    _terrainAnswered = true;
    _terrainAvailable = available;
    _terrainHeights = available ? heights : SegmentHeights();
    // Once per tap: the vehicle's actual height above ground at the tap, from the same terrain data as the checkbox
    if (available && !std::isfinite(_params.heightAboveGroundM)) {
        const double originTerrainAmslM =
            (!heights.isEmpty() && !heights.first().isEmpty()) ? heights.first().first() : qQNaN();
        const bool known = std::isfinite(_params.altitudeAmslM) && std::isfinite(originTerrainAmslM);
        _params.heightAboveGroundM = known ? std::round(_params.altitudeAmslM - originTerrainAmslM) : _params.altitudeM;
    }
    _lowestClearanceM = qQNaN();
    _updateClearance();
    emit changed();
    // A checked box over an area without terrain data can't be flown, and greyed out it couldn't be unchecked
    if (!available && _params.terrainFollow && editing()) {
        _params.terrainFollow = false;
        _rebuild();
    }
}
