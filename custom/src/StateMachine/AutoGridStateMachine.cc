#include "AutoGridStateMachine.h"

#include <cmath>
#include <limits>

#include <QtStateMachine/QFinalState>

#include "AudioOutput.h"
#include "CustomLoggingCategory.h"
#include "CustomPlugin.h"
#include "CustomSettings.h"
#include "DelayState.h"
#include "Fact.h"
#include "FunctionState.h"
#include "MissionManager.h"
#include "ParameterManager.h"
#include "SayState.h"
#include "SetFlightModeState.h"
#include "UploadMissionState.h"
#include "Vehicle.h"

QString AutoGridStateMachine::checkVehicle(Vehicle* vehicle)
{
    if (!vehicle) {
        return tr("No vehicle connected");
    }
    if (!vehicle->airborne()) {
        return tr("Vehicle must be flying to start a grid");
    }
    if (!vehicle->coordinate().isValid()) {
        return tr("Vehicle has no valid position for a grid");
    }
    return QString();
}

AutoGridSurvey::Params AutoGridStateMachine::latchParams(Vehicle* vehicle, CustomSettings* settings,
                                                         double unroundedHeadingDeg)
{
    AutoGridSurvey::Params params;
    if (!vehicle || !settings) {
        return params;
    }

    params.origin = vehicle->coordinate();
    if (std::isfinite(unroundedHeadingDeg)) {
        params.headingDeg = CustomPlugin::normalizeHeading(unroundedHeadingDeg);
    } else {
        params.headingDeg = CustomPlugin::normalizeHeading(vehicle->heading()->rawValue().toDouble());
        qCWarning(CustomPluginLog) << "Auto Grid: no unrounded yaw from the vehicle yet, latching its whole-degree"
                                   << "heading" << params.headingDeg;
    }
    params.altitudeM = vehicle->altitudeRelative()->rawValue().toDouble();
    params.altitudeAmslM = vehicle->altitudeAMSL()->rawValue().toDouble();

    params.laneDirection = (settings->gridLaneDirection()->rawValue().toUInt() == CustomSettings::GridLanesAcross)
                               ? AutoGridSurvey::LaneDirection::Across
                               : AutoGridSurvey::LaneDirection::Along;
    params.widthM = settings->gridWidth()->rawValue().toDouble();
    params.depthM = settings->gridDepth()->rawValue().toDouble();
    params.spacingM = settings->gridLaneSpacing()->rawValue().toDouble();
    params.cruiseSpeedMS = settings->gridCruiseSpeed()->rawValue().toDouble();
    params.startSide = (settings->gridStartSide()->rawValue().toUInt() == CustomSettings::GridStartRight)
                           ? AutoGridSurvey::StartSide::Right
                           : AutoGridSurvey::StartSide::Left;
    params.turnaroundM = settings->gridTurnaroundDistance()->rawValue().toDouble();
    params.alternateTransects = settings->gridAlternateTransects()->rawValue().toBool();
    params.terrainFollow = false;

    params.maxSpeedMS = std::numeric_limits<double>::quiet_NaN();
    ParameterManager* const parameterManager = vehicle->parameterManager();
    static const QString maxSpeedParam = QStringLiteral("MPC_XY_VEL_MAX");
    if (parameterManager && parameterManager->parameterExists(ParameterManager::defaultComponentId, maxSpeedParam)) {
        if (Fact* const maxSpeed =
                parameterManager->getParameter(ParameterManager::defaultComponentId, maxSpeedParam)) {
            params.maxSpeedMS = maxSpeed->rawValue().toDouble();
        }
    }
    return params;
}

AutoGridStateMachine::ModeChange AutoGridStateMachine::classifyFlightModeChange(const QString& flightMode,
                                                                                bool missionStarted, bool atMissionEnd,
                                                                                const QString& missionFlightMode,
                                                                                const QString& holdFlightMode)
{
    if (flightMode == missionFlightMode) {
        return ModeChange::Continue;
    }
    if (missionStarted && atMissionEnd && (flightMode == holdFlightMode)) {
        return ModeChange::Complete;
    }
    return ModeChange::Cancel;
}

bool AutoGridStateMachine::isAtMissionEnd(int finalWireSeq, int currentWireIndex)
{
    return (finalWireSeq >= 0) && (currentWireIndex >= finalWireSeq);
}

QString AutoGridStateMachine::logLine(const AutoGridSurvey::Params& params, int laneCount, int itemCount,
                                      const QString& summary)
{
    return QStringLiteral(
               "Auto Grid: origin %1, %2 heading %3 alt %4 width %5 depth %6 spacing %7 speed %8 side %9 "
               "turnaround %10 alternate %11 terrain %12 heightAboveGround %13 amsl %14 maxSpeed %15 lanes %16 items "
               "%17 "
               "summary \"%18\" direction %19")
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
        .arg(itemCount)
        .arg(summary)
        .arg(AutoGridSurvey::lanesAlong(params) ? QStringLiteral("Along") : QStringLiteral("Across"));
}

AutoGridStateMachine::AutoGridStateMachine(const AutoGridSurvey::Params& params, const QList<MissionItem*>& planItems,
                                           QObject* parent, std::function<void(const QString&)> modeRequest)
    : CustomStateMachine(QStringLiteral("Grid"), parent)
    , _params(params)
    , _finalWireSeq(AutoGridSurveyBuilder::finalWireSeq(planItems))
{
    // Any mode change from confirm on is classified by the grid's own rules, not the Hold/allowed-mode rule
    setEventMode(CancelOnFlightModeChange);
    setFlightModeChangeHandler([this](const QString& flightMode) { _handleFlightModeChange(flightMode); });

    Vehicle* const gridVehicle = vehicle();
    _lastFlightMode = gridVehicle->flightMode();
    // A disarm leaves the mode as it was, so it would otherwise never end the grid
    connect(gridVehicle, &Vehicle::armedChanged, this, [this](bool armed) {
        if (!armed && !_completing) {
            cancel();
        }
    });

    auto uploadState = new UploadMissionState(this, gridVehicle, planItems);
    auto settleState = new DelayState(this, kPostUploadSettleMsecs);
    // 1 is wire item 0 on PX4: Vehicle subtracts the home item. A cancel during the settle must send nothing.
    auto setCurrentState = new FunctionState(QStringLiteral("SetCurrentMissionItem"), this, [this, gridVehicle]() {
        if (!stopping()) {
            gridVehicle->setCurrentMissionSequence(1);
        }
    });
    auto missionModeState = new SetFlightModeState(this, gridVehicle->missionFlightMode());
    missionModeState->setRetry(kMissionSwitchRetryMsecs, kMissionSwitchAttempts);
    if (modeRequest) {
        missionModeState->setModeRequest(std::move(modeRequest));
    }
    auto missionStartedState =
        new SayState(QStringLiteral("AnnounceGridStarted"), this, QStringLiteral("Grid started"));
    // From here the machine only watches. Hold counts as complete only once gridComplete has a state to leave.
    auto monitorState = new QState(this);
    monitorState->setObjectName(QStringLiteral("MonitorGrid"));
    connect(monitorState, &QState::entered, this, [this]() { _missionStarted = true; });
    auto announceCompleteState =
        new SayState(QStringLiteral("AnnounceGridComplete"), this, QStringLiteral("Grid complete"));
    auto finalState = new QFinalState(this);

    uploadState->addTransition(uploadState, &UploadMissionState::uploadComplete, settleState);
    settleState->addTransition(settleState, &DelayState::advance, setCurrentState);
    setCurrentState->addTransition(setCurrentState, &FunctionState::advance, missionModeState);
    missionModeState->addTransition(missionModeState, &SetFlightModeState::flightModeChanged, missionStartedState);
    missionStartedState->addTransition(missionStartedState, &SayState::advance, monitorState);
    monitorState->addTransition(this, &AutoGridStateMachine::gridComplete, announceCompleteState);
    announceCompleteState->addTransition(announceCompleteState, &SayState::advance, finalState);

    setInitialState(uploadState);
}

void AutoGridStateMachine::_handleFlightModeChange(const QString& flightMode)
{
    if (_completing) {
        return;
    }
    // Vehicle re-emits the unchanged mode when its mode list updates (seen during the post-upload settle). Only a
    // real change is the pilot's, GCS's or a failsafe's.
    if (flightMode == _lastFlightMode) {
        qCDebug(CustomPluginLog) << "Grid flight mode unchanged:" << flightMode;
        return;
    }
    _lastFlightMode = flightMode;

    Vehicle* const gridVehicle = vehicle();
    const int currentIndex = gridVehicle->missionManager()->currentIndex();
    const ModeChange change =
        classifyFlightModeChange(flightMode, _missionStarted, isAtMissionEnd(_finalWireSeq, currentIndex),
                                 gridVehicle->missionFlightMode(), gridVehicle->pauseFlightMode());
    qCDebug(CustomPluginLog) << "Grid flight mode change:" << flightMode << "missionStarted:" << _missionStarted
                             << "currentIndex:" << currentIndex << "change:" << static_cast<int>(change);

    switch (change) {
        case ModeChange::Continue:
            break;
        case ModeChange::Complete:
            _completing = true;
            emit gridComplete();
            break;
        case ModeChange::Cancel:
            cancel();
            break;
    }
}
