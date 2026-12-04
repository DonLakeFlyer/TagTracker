#include "AutoGridSurveyBuilder.h"

#include <algorithm>
#include <cmath>

#include <QtCore/QCoreApplication>
#include <QtCore/QHash>
#include <QtCore/QScopeGuard>
#include <QtCore/QSettings>
#include <QtCore/QtMath>
#include <QtCore/QtNumeric>

#include "CameraCalc.h"
#include "CustomLoggingCategory.h"
#include "MissionController.h"
#include "MissionItem.h"
#include "MissionSettingsItem.h"
#include "PlanMasterController.h"
#include "QGCGeo.h"
#include "QGroundControlQmlGlobal.h"
#include "QmlObjectListModel.h"
#include "SimpleMissionItem.h"
#include "SpeedSection.h"
#include "SurveyComplexItem.h"
#include "Vehicle.h"

namespace {

/// Survey and CameraCalc keep their options as SettingsFacts in this group: the Plan view's remembered defaults
QHash<QString, QVariant> autoGridSurveySettingsSnapshot()
{
    QSettings settings;
    settings.beginGroup(QString::fromLatin1(SurveyComplexItem::settingsGroup));
    QHash<QString, QVariant> values;
    for (const QString& key : settings.allKeys()) {
        values.insert(key, settings.value(key));
    }
    return values;
}

void autoGridSurveySettingsRestore(const QHash<QString, QVariant>& values)
{
    QSettings settings;
    settings.beginGroup(QString::fromLatin1(SurveyComplexItem::settingsGroup));
    for (const QString& key : settings.allKeys()) {
        if (!values.contains(key)) {
            settings.remove(key);
        }
    }
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
        if (settings.value(it.key()) != it.value()) {
            settings.setValue(it.key(), it.value());
        }
    }
}

QString autoGridSurveyTr(const char* text)
{
    return QCoreApplication::translate("AutoGridSurvey", text);
}

double autoGridPathLengthM(const QVariantList& path)
{
    double length = 0.0;
    for (qsizetype i = 1; i < path.count(); i++) {
        length += path[i - 1].value<QGeoCoordinate>().distanceTo(path[i].value<QGeoCoordinate>());
    }
    return length;
}

}  // namespace

namespace AutoGridSurvey {

double flightAltitudeM(const Params& params)
{
    return params.terrainFollow ? params.heightAboveGroundM : params.altitudeM;
}

QString validate(const Params& params)
{
    const double numbers[] = {params.headingDeg, params.altitudeM,     params.widthM,     params.depthM,
                              params.spacingM,   params.cruiseSpeedMS, params.turnaroundM};
    for (const double value : numbers) {
        if (!std::isfinite(value)) {
            return autoGridSurveyTr("Grid parameters must be finite numbers.");
        }
    }
    if (!params.origin.isValid()) {
        return autoGridSurveyTr("The grid origin is not a valid position.");
    }
    if ((params.headingDeg < 0.0) || (params.headingDeg >= 360.0)) {
        return autoGridSurveyTr("Heading must be from 0 up to 360 degrees.");
    }
    if (params.terrainFollow) {
        if (!std::isfinite(params.heightAboveGroundM)) {
            return autoGridSurveyTr("The height above ground isn't known.");
        }
        if (params.heightAboveGroundM < MIN_GRID_ALTITUDE_M) {
            return autoGridSurveyTr("Height above ground must be at least %1 m to start a grid.")
                .arg(MIN_GRID_ALTITUDE_M);
        }
    } else if (params.altitudeM < MIN_GRID_ALTITUDE_M) {
        return autoGridSurveyTr("Altitude must be at least %1 m to start a grid.").arg(MIN_GRID_ALTITUDE_M);
    }
    if ((params.widthM <= 0.0) || (params.depthM <= 0.0) || (params.spacingM <= 0.0)) {
        return autoGridSurveyTr("Grid width, depth and lane spacing must be greater than 0.");
    }
    if (lanesAlong(params)) {
        if (params.spacingM > params.widthM) {
            return autoGridSurveyTr("Lane spacing must not be more than the grid width.");
        }
        // An even lane count ends the survey at the near end, on the tap row
        const double gaps = params.widthM / params.spacingM;
        if ((std::abs(gaps - std::round(gaps)) > 1e-9) || ((qRound(gaps) % 2) == 0)) {
            return autoGridSurveyTr("With lanes along the heading the width must be an odd number of lane spacings.");
        }
    } else if (params.spacingM > params.depthM) {
        return autoGridSurveyTr("Lane spacing must not be more than the grid depth.");
    }
    if (params.turnaroundM < 0.0) {
        return autoGridSurveyTr("Turnaround distance must not be negative.");
    }
    if (params.cruiseSpeedMS <= 0.0) {
        return autoGridSurveyTr("Flight speed must be greater than 0.");
    }
    if (std::isfinite(params.maxSpeedMS) && (params.cruiseSpeedMS > params.maxSpeedMS)) {
        return autoGridSurveyTr("Flight speed %1 m/s is above the vehicle maximum of %2 m/s.")
            .arg(params.cruiseSpeedMS)
            .arg(params.maxSpeedMS);
    }
    return QString();
}

QGeoCoordinate cellToCoordinate(const QGeoCoordinate& origin, double headingDeg, double x, double y)
{
    const double psi = qDegreesToRadians(headingDeg);
    const double north = y * std::cos(psi) - x * std::sin(psi);
    const double east = y * std::sin(psi) + x * std::cos(psi);
    QGeoCoordinate coordinate;
    QGCGeo::convertNedToGeo(north, east, 0.0, QGeoCoordinate(origin.latitude(), origin.longitude()), coordinate);
    // Latitude and longitude only, as for any polygon vertex QGC makes
    return QGeoCoordinate(coordinate.latitude(), coordinate.longitude());
}

QPointF coordinateToCell(const QGeoCoordinate& origin, double headingDeg, const QGeoCoordinate& coordinate)
{
    double north = 0.0;
    double east = 0.0;
    double down = 0.0;
    QGCGeo::convertGeoToNed(QGeoCoordinate(coordinate.latitude(), coordinate.longitude()),
                            QGeoCoordinate(origin.latitude(), origin.longitude()), north, east, down);
    const double psi = qDegreesToRadians(headingDeg);
    return QPointF(-north * std::sin(psi) + east * std::cos(psi), north * std::cos(psi) + east * std::sin(psi));
}

double laneSpanM(const Params& params)
{
    return lanesAlong(params) ? params.widthM : params.depthM;
}

double crossLaneOffsetM(const Params& params, const QPointF& cell)
{
    return lanesAlong(params) ? (cell.x() + params.widthM / 2.0) : cell.y();
}

QList<QGeoCoordinate> cellPolygon(const Params& params, double laneShiftM, double extraWidthM)
{
    const auto corner = [&params](double x, double y) {
        return cellToCoordinate(params.origin, params.headingDeg, x, y);
    };
    if (lanesAlong(params)) {
        const double left = -params.widthM / 2.0 - params.spacingM / 2.0 + laneShiftM;
        const double right = params.widthM / 2.0 + params.spacingM / 2.0 + laneShiftM;
        const double near = params.turnaroundM;
        const double far = params.turnaroundM + params.depthM + extraWidthM;
        return {corner(right, near), corner(right, far), corner(left, far), corner(left, near)};
    }
    const double halfWidth = (params.widthM + extraWidthM) / 2.0;
    const double front = -params.spacingM / 2.0 + laneShiftM;
    const double back = params.depthM + params.spacingM / 2.0 + laneShiftM;
    return {corner(-halfWidth, front), corner(halfWidth, front), corner(halfWidth, back), corner(-halfWidth, back)};
}

QGeoCoordinate leadInCoordinate(const Params& params, const QGeoCoordinate& surveyFirstWaypoint)
{
    const QPointF first = coordinateToCell(params.origin, params.headingDeg, surveyFirstWaypoint);
    return cellToCoordinate(params.origin, params.headingDeg, first.x(),
                            std::min(first.y() + LEAD_IN_AHEAD_M, params.depthM));
}

QGeoCoordinate leadOutCoordinate(const Params& params, const QGeoCoordinate& surveyLastWaypoint)
{
    const QPointF last = coordinateToCell(params.origin, params.headingDeg, surveyLastWaypoint);
    return cellToCoordinate(params.origin, params.headingDeg, last.x(), std::max(last.y() - LEAD_OUT_BACK_M, 0.0));
}

double gridAngleDeg(double headingDeg)
{
    const double angle = std::fmod(std::fmod(headingDeg + 90.0, 360.0) + 360.0, 360.0);
    return (angle >= 360.0) ? 0.0 : angle;
}

double surveyGridAngleDeg(const QList<QGeoCoordinate>& polygon)
{
    if (polygon.count() < 2) {
        return qQNaN();
    }
    // As Survey converts its polygon: QGCGeo's local plane at the first vertex (north, east)
    double north = 0.0;
    double east = 0.0;
    double down = 0.0;
    QGCGeo::convertGeoToNed(polygon[1], polygon[0], north, east, down);
    return gridAngleDeg(qRadiansToDegrees(std::atan2(east, north)) - 90.0);
}

QString summaryLine(const Params& params, double estimatedTimeS)
{
    const QString altitudeText = QString::number(flightAltitudeM(params), 'f', 0);
    const QString altitude = params.terrainFollow ? autoGridSurveyTr("alt %1 m above terrain").arg(altitudeText)
                                                  : autoGridSurveyTr("alt %1 m").arg(altitudeText);
    return QStringLiteral("%1×%2 m, %3 m lanes, ~%4 min, %5")
        .arg(QString::number(params.widthM, 'g', 6))
        .arg(QString::number(params.depthM, 'g', 6))
        .arg(QString::number(params.spacingM, 'g', 6))
        .arg(QString::number(estimatedTimeS / 60.0, 'f', 1))
        .arg(altitude);
}

}  // namespace AutoGridSurvey

AutoGridSurveyBuilder::AutoGridSurveyBuilder(const AutoGridSurvey::Params& params, QObject* parent,
                                             int terrainTimeoutMsecs)
    : QObject(parent)
    , _params(params)
{
    _terrainTimer.setSingleShot(true);
    _terrainTimer.setInterval(terrainTimeoutMsecs);
    connect(&_terrainTimer, &QTimer::timeout, this, [this]() {
        _setState(State::Failed, tr("Terrain data isn't available for this grid. Turn off terrain following."));
    });

    _build();
}

AutoGridSurveyBuilder::~AutoGridSurveyBuilder() = default;

SurveyComplexItem* AutoGridSurveyBuilder::survey() const
{
    return _survey.data();
}

SimpleMissionItem* AutoGridSurveyBuilder::leadInItem() const
{
    return _leadInItem.data();
}

SimpleMissionItem* AutoGridSurveyBuilder::leadOutItem() const
{
    return _leadOutItem.data();
}

SimpleMissionItem* AutoGridSurveyBuilder::returnItem() const
{
    return _returnItem.data();
}

QString AutoGridSurveyBuilder::summary() const
{
    return std::isfinite(_estimatedTimeS) ? AutoGridSurvey::summaryLine(_params, _estimatedTimeS) : QString();
}

void AutoGridSurveyBuilder::_build()
{
    if (const QString error = AutoGridSurvey::validate(_params); !error.isEmpty()) {
        _setState(State::Failed, error);
        return;
    }

    // Survey's options are written to the Plan view's remembered defaults as they're set. Put those back afterwards;
    // the survey keeps its own values in memory.
    const QHash<QString, QVariant> planViewSurveySettings = autoGridSurveySettingsSnapshot();
    const auto restoreSurveySettings =
        qScopeGuard([&planViewSurveySettings]() { autoGridSurveySettingsRestore(planViewSurveySettings); });

    // Offline and in Plan-view mode: the plan is never attached to a vehicle, and terrain-calculated altitudes are
    // only queried outside the Fly View. The offline vehicle follows the connected vehicle's firmware and class.
    _planMasterController = new PlanMasterController(this);
    _planMasterController->setFlyView(false);
    MissionController* const missionController = _planMasterController->missionController();
    missionController->start(false /* flyView */);

    if (!_planMasterController->controllerVehicle()->multiRotor()) {
        _setState(State::Failed, tr("Auto Grid needs a multirotor."));
        return;
    }

    missionController->setHomePosition(_params.origin);

    // Mission start flight speed, as the Plan view sets it
    MissionSettingsItem* const settingsItem = missionController->visualItems()->value<MissionSettingsItem*>(0);
    if (!settingsItem) {
        _setState(State::Failed, tr("Internal error: the plan has no mission settings."));
        return;
    }
    settingsItem->speedSection()->setSpecifyFlightSpeed(true);
    settingsItem->speedSection()->flightSpeed()->setRawValue(_params.cruiseSpeedMS);
    // The Plan view puts its planned home on the ground at the home coordinate (terrain there). Ours is the Grid tap
    // point, so a relative altitude is drawn from the vehicle's own home altitude instead: home AMSL + h is then the
    // vehicle's AMSL altitude at the tap.
    if (!_params.terrainFollow && std::isfinite(_params.altitudeAmslM)) {
        disconnect(settingsItem, &VisualMissionItem::terrainAltitudeChanged, settingsItem, nullptr);
        settingsItem->plannedHomePositionAltitude()->setRawValue(_params.altitudeAmslM - _params.altitudeM);
    }

    _survey = qobject_cast<SurveyComplexItem*>(
        missionController->insertComplexMissionItem(SurveyComplexItem::canonicalName, _params.origin, -1));
    if (!_survey) {
        _setState(State::Failed, tr("Internal error: QGC could not create the survey."));
        return;
    }

    // Survey options are remembered settings, so every one that shapes the path is set, not left to the last value
    CameraCalc* const cameraCalc = _survey->cameraCalc();
    if (!cameraCalc->isManualCamera()) {
        cameraCalc->setCameraBrand(CameraCalc::xlatManualCameraName());
    }
    if (!cameraCalc->isManualCamera()) {
        _setState(State::Failed, tr("Internal error: the survey camera could not be set to manual."));
        return;
    }
    cameraCalc->valueSetIsDistance()->setRawValue(true);
    cameraCalc->adjustedFootprintFrontal()->setRawValue(0.0);  // No camera triggering
    cameraCalc->adjustedFootprintSide()->setRawValue(_params.spacingM);
    cameraCalc->distanceToSurface()->setRawValue(AutoGridSurvey::flightAltitudeM(_params));
    cameraCalc->setDistanceMode(_params.terrainFollow ? QGroundControlQmlGlobal::AltitudeFrameCalcAboveTerrain
                                                      : QGroundControlQmlGlobal::AltitudeFrameRelative);
    _survey->hoverAndCapture()->setRawValue(false);
    _survey->refly90Degrees()->setRawValue(false);
    _survey->cameraTriggerInTurnAround()->setRawValue(true);
    _survey->splitConcavePolygons()->setRawValue(false);
    _survey->turnAroundDistance()->setRawValue(_params.turnaroundM);
    _survey->flyAlternateTransects()->setRawValue(_params.alternateTransects);
    const QList<QGeoCoordinate> unshiftedPolygon = AutoGridSurvey::cellPolygon(_params);
    _survey->gridAngle()->setRawValue(AutoGridSurvey::surveyGridAngleDeg(unshiftedPolygon));
    _survey->surveyAreaPolygon()->setPath(unshiftedPolygon);

    const int pointsPerTransect = (_params.turnaroundM > 0.0) ? 4 : 2;
    if (_survey->visualTransectPoints().count() < pointsPerTransect) {
        _setState(State::Failed, tr("The survey has no lanes. Increase the size or reduce the lane spacing."));
        return;
    }
    if (!_placeLanesOnRows()) {
        return;
    }
    _chooseEntryLocation();

    const QVariantList transectPoints = _survey->visualTransectPoints();
    const bool across = !AutoGridSurvey::lanesAlong(_params);
    _flightPath.clear();
    _flightPath.append(QVariant::fromValue(_params.origin));
    if (across) {
        // The one item before the survey, after the mission start items (visual item 0): ahead of Survey's first
        // waypoint, so that the vehicle turns onto the start row instead of stopping and reversing on it
        const QGeoCoordinate leadIn =
            AutoGridSurvey::leadInCoordinate(_params, transectPoints.first().value<QGeoCoordinate>());
        _leadInItem = _insertWaypoint(leadIn, 1);
        if (!_leadInItem) {
            _setState(State::Failed, tr("Internal error: QGC could not create the lead-in waypoint."));
            return;
        }
        _flightPath.append(QVariant::fromValue(leadIn));
    }
    _flightPath.append(transectPoints);
    if (across) {
        // After the survey: off the last row the way the vehicle came onto the first
        const QGeoCoordinate leadOut =
            AutoGridSurvey::leadOutCoordinate(_params, transectPoints.last().value<QGeoCoordinate>());
        _leadOutItem = _insertWaypoint(leadOut, -1);
        if (!_leadOutItem) {
            _setState(State::Failed, tr("Internal error: QGC could not create the lead-out waypoint."));
            return;
        }
        _flightPath.append(QVariant::fromValue(leadOut));
    }
    // Back to the Grid tap point, where the mission ends hovering
    _returnItem = _insertWaypoint(_params.origin, -1);
    if (!_returnItem) {
        _setState(State::Failed, tr("Internal error: QGC could not create the return waypoint."));
        return;
    }
    _flightPath.append(QVariant::fromValue(_params.origin));
    _laneCount = static_cast<int>(transectPoints.count() / pointsPerTransect);
    _estimatedTimeS = autoGridPathLengthM(_flightPath) / _params.cruiseSpeedMS + _survey->additionalTimeDelay();

    if (_estimatedTimeS > AutoGridSurvey::MAX_GRID_TIME_S) {
        _setState(State::Failed,
                  tr("Grid would take about %1 min (limit %2 min). Reduce the size or increase the lane spacing.")
                      .arg(std::ceil(_estimatedTimeS / 60.0))
                      .arg(AutoGridSurvey::MAX_GRID_TIME_S / 60.0));
        return;
    }

    for (VisualMissionItem* const item : _missionItems()) {
        connect(item, &VisualMissionItem::readyForSaveStateChanged, this, &AutoGridSurveyBuilder::_checkReady);
        connect(item, &VisualMissionItem::terrainQueryFailedChanged, this, &AutoGridSurveyBuilder::_checkReady);
    }
    _terrainTimer.start();
    _checkReady();
}

QList<double> AutoGridSurveyBuilder::laneRows() const
{
    QList<double> rows;
    if (!_survey) {
        return rows;
    }
    const QVariantList points = _survey->visualTransectPoints();
    const int pointsPerTransect = (_params.turnaroundM > 0.0) ? 4 : 2;
    for (qsizetype first = 0; first + pointsPerTransect <= points.count(); first += pointsPerTransect) {
        double sum = 0.0;
        for (int i = 0; i < pointsPerTransect; i++) {
            sum += AutoGridSurvey::crossLaneOffsetM(
                _params, AutoGridSurvey::coordinateToCell(_params.origin, _params.headingDeg,
                                                          points[first + i].value<QGeoCoordinate>()));
        }
        rows.append(sum / pointsPerTransect);
    }
    std::sort(rows.begin(), rows.end());
    return rows;
}

double AutoGridSurveyBuilder::_nearestLaneRow() const
{
    const QList<double> rows = laneRows();
    const auto nearest =
        std::min_element(rows.cbegin(), rows.cend(), [](double a, double b) { return std::abs(a) < std::abs(b); });
    return (nearest == rows.cend()) ? qQNaN() : *nearest;
}

bool AutoGridSurveyBuilder::_placeLanesOnRows()
{
    // Survey sweeps its lines s apart from an offset set by the polygon's bounding box
    // (SurveyComplexItem::_rebuildTransectsPhase1WorkerSinglePolygon: centre − 0.75 × diagonal), not from our origin.
    // Moving the polygon moves that box with it and leaves its diagonal unchanged, so the lanes move with the polygon:
    // moving it across the lanes by minus the offset of the lane nearest lane 0's row puts every lane on its row, k·s
    // from lane 0's. The lanes are then s/2 ∓ that offset from the polygon's edges beside them.
    double nearest = _nearestLaneRow();
    if (!std::isfinite(nearest)) {
        _setState(State::Failed, tr("The survey has no lanes. Increase the size or reduce the lane spacing."));
        return false;
    }
    if ((_params.spacingM / 2.0 - std::abs(nearest)) < AutoGridSurvey::LANE_EDGE_MARGIN_MIN_M) {
        // A lane would lie on an edge (a near-tie, e.g. round sizes at 45°): lengthen the polygon along the lanes,
        // which moves the lanes between the edges, and measure again
        _extraWidthM = AutoGridSurvey::LANE_EDGE_WIDTH_NUDGE_M;
        _survey->surveyAreaPolygon()->setPath(AutoGridSurvey::cellPolygon(_params, 0.0, _extraWidthM));
        nearest = _nearestLaneRow();
        if (!std::isfinite(nearest)) {
            _setState(State::Failed, tr("The survey has no lanes. Increase the size or reduce the lane spacing."));
            return false;
        }
    }
    _laneShiftM = -nearest;
    _polygon = AutoGridSurvey::cellPolygon(_params, _laneShiftM, _extraWidthM);
    _survey->surveyAreaPolygon()->setPath(_polygon);

    // Survey's own lanes, checked rather than assumed: span/s + 1 of them for a whole number of lanes, lane k on k·s
    const QList<double> rows = laneRows();
    const double lanes = AutoGridSurvey::laneSpanM(_params) / _params.spacingM;
    const bool wholeLanes = std::abs(lanes - std::round(lanes)) < 1e-9;
    bool onRows = !rows.isEmpty() && (!wholeLanes || (rows.count() == qRound(lanes) + 1));
    for (qsizetype k = 0; onRows && (k < rows.count()); k++) {
        onRows = std::abs(rows[k] - (k * _params.spacingM)) <= AutoGridSurvey::LANE_ROW_TOLERANCE_M;
    }
    if (!onRows) {
        qCWarning(CustomPluginLog) << "Auto Grid lanes off their rows, shift" << _laneShiftM << "extra width"
                                   << _extraWidthM << "rows" << rows;
        _setState(State::Failed,
                  tr("Internal error: Survey's lanes aren't on the grid rows. Change the lane spacing."));
        return false;
    }
    return true;
}

void AutoGridSurveyBuilder::_chooseEntryLocation()
{
    // The entry corner nearest the origin on the start side: across the heading, the start row's turnaround on that
    // side; along it, the near turnaround of the lane on that edge. Survey's four entry locations are tried with
    // rotateEntryPoint(), as the Plan view's button does, and the one whose path starts nearest that corner is kept.
    const double sigma = (_params.startSide == AutoGridSurvey::StartSide::Left) ? -1.0 : 1.0;
    const double entryX = AutoGridSurvey::lanesAlong(_params) ? (sigma * _params.widthM / 2.0)
                                                              : (sigma * (_params.widthM / 2.0 + _params.turnaroundM));
    const QGeoCoordinate target = AutoGridSurvey::cellToCoordinate(_params.origin, _params.headingDeg, entryX, 0.0);

    constexpr int entryLocationCount = SurveyComplexItem::EntryLocationLast + 1;
    int bestRotation = 0;
    double bestDistance = std::numeric_limits<double>::max();
    for (int rotation = 0; rotation < entryLocationCount; rotation++) {
        const double distance = _survey->visualTransectPoints().first().value<QGeoCoordinate>().distanceTo(target);
        if (distance < bestDistance) {
            bestDistance = distance;
            bestRotation = rotation;
        }
        _survey->rotateEntryPoint();
    }
    for (int rotation = 0; rotation < bestRotation; rotation++) {
        _survey->rotateEntryPoint();
    }
}

SimpleMissionItem* AutoGridSurveyBuilder::_insertWaypoint(const QGeoCoordinate& coordinate, int visualItemIndex)
{
    // At the survey's altitude, terrain-calculated with terrain following
    SimpleMissionItem* const item = qobject_cast<SimpleMissionItem*>(
        _planMasterController->missionController()->insertSimpleMissionItem(coordinate, visualItemIndex));
    if (item) {
        item->setAltitudeFrame(_params.terrainFollow ? QGroundControlQmlGlobal::AltitudeFrameCalcAboveTerrain
                                                     : QGroundControlQmlGlobal::AltitudeFrameRelative);
        item->altitude()->setRawValue(AutoGridSurvey::flightAltitudeM(_params));
    }
    return item;
}

QList<VisualMissionItem*> AutoGridSurveyBuilder::_missionItems() const
{
    QList<VisualMissionItem*> items;
    for (VisualMissionItem* const item : std::initializer_list<VisualMissionItem*>{
             _leadInItem.data(), _survey.data(), _leadOutItem.data(), _returnItem.data()}) {
        if (item) {
            items.append(item);
        }
    }
    return items;
}

void AutoGridSurveyBuilder::_checkReady()
{
    const bool across = !AutoGridSurvey::lanesAlong(_params);
    if (_state != State::Building || !_survey || !_returnItem || (across && (!_leadInItem || !_leadOutItem))) {
        return;
    }
    // Plan-view items look up terrain for display even at a relative altitude: only a terrain grid needs it
    if (_params.terrainFollow) {
        const QList<VisualMissionItem*> items = _missionItems();
        if (std::any_of(items.cbegin(), items.cend(),
                        [](const VisualMissionItem* item) { return item->terrainQueryFailed(); })) {
            _setState(State::Failed, tr("Terrain data isn't available for this grid. Turn off terrain following."));
            return;
        }
    }
    if (_planMasterController->missionController()->readyForSaveState() == VisualMissionItem::ReadyForSave) {
        _setState(State::Ready);
    }
}

void AutoGridSurveyBuilder::_setState(State state, const QString& error)
{
    if (_state != State::Building) {
        return;
    }
    _terrainTimer.stop();
    _state = state;
    _error = error;
    if (state == State::Failed) {
        qCDebug(CustomPluginLog) << "Auto Grid survey build failed:" << error;
    }
    emit stateChanged();
}

QList<MissionItem*> AutoGridSurveyBuilder::planItems(QObject* missionItemParent) const
{
    QList<MissionItem*> items;
    if (!ready() || !_planMasterController) {
        return items;
    }

    // MissionController::_convertToMissionItems, the conversion QGC uses for every send
    QmlObjectListModel* const visualItems = _planMasterController->missionController()->visualItems();
    int lastSequenceNumber = 0;
    for (int i = 0; i < visualItems->count(); i++) {
        VisualMissionItem* const visualItem = visualItems->value<VisualMissionItem*>(i);
        lastSequenceNumber = visualItem->lastSequenceNumber();
        visualItem->appendMissionItems(items, missionItemParent);
    }
    if (MissionSettingsItem* const settingsItem = visualItems->value<MissionSettingsItem*>(0)) {
        (void) settingsItem->addMissionEndAction(items, lastSequenceNumber + 1, missionItemParent);
    }
    return items;
}
