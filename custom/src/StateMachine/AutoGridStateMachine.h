#pragma once

#include <functional>

#include <QtCore/QList>
#include <QtCore/QString>

#include "AutoGridSurveyBuilder.h"
#include "CustomStateMachine.h"

class CustomSettings;
class MissionItem;
class Vehicle;

/// Auto Grid (docs/AUTO_GRID_SPEC.md §6, §9, §14): uploads the survey plan, makes its first item current, switches to
/// Mission, then only watches. It ends as complete when the mission finishes (Hold with the final waypoint, back at
/// the origin, current), and as cancelled on any other mode change. After the switch to Mission it never sends
/// anything to the vehicle.
class AutoGridStateMachine : public CustomStateMachine
{
    Q_OBJECT

public:
    /// What a flight mode change means for a running grid
    enum class ModeChange
    {
        Continue,  ///< Mission: the grid is (still) flying
        Complete,  ///< Hold with the final waypoint current: the mission finished, hovering at the origin
        Cancel,    ///< Anything else: the pilot, GCS or a failsafe has taken over
    };

    /// Preconditions shared by the toolstrip action and the start: an empty string, or the reason the grid can't
    /// start. Doesn't check for other running machines.
    [[nodiscard]] static QString checkVehicle(Vehicle* vehicle);

    /// Grid parameters from the settings and the vehicle pose now: origin, heading normalised to [0, 360),
    /// relative altitude and MPC_XY_VEL_MAX (NaN when the vehicle doesn't have it). Terrain following is off.
    /// The heading is unroundedHeadingDeg (CustomPlugin::unroundedHeadingDeg): QGC's heading() Fact is truncated to
    /// whole degrees, which would turn every grid up to 1° anticlockwise of the nose. Without it (NaN: no attitude
    /// message yet) heading() is used, with a warning.
    [[nodiscard]] static AutoGridSurvey::Params latchParams(Vehicle* vehicle, CustomSettings* settings,
                                                            double unroundedHeadingDeg);

    /// Pure classification of a mode change. missionStarted: the machine has switched the vehicle to Mission.
    /// atMissionEnd: the mission's current item is the final (return) waypoint.
    [[nodiscard]] static ModeChange classifyFlightModeChange(const QString& flightMode, bool missionStarted,
                                                             bool atMissionEnd, const QString& missionFlightMode,
                                                             const QString& holdFlightMode);

    /// True when the vehicle's current mission item (wire seq, as MissionManager::currentIndex reports it) is the
    /// final waypoint or later.
    [[nodiscard]] static bool isAtMissionEnd(int finalWireSeq, int currentWireIndex);

    /// The single log line written for each grid.
    [[nodiscard]] static QString logLine(const AutoGridSurvey::Params& params, int laneCount, int itemCount,
                                         const QString& summary);

    /// planItems: the plan as QGC sends it, home item first (AutoGridSurveyBuilder::planItems). The machine owns them.
    /// modeRequest replaces Vehicle::setFlightMode for the Mission request (tests stand in for a vehicle that ignores
    /// it).
    AutoGridStateMachine(const AutoGridSurvey::Params& params, const QList<MissionItem*>& planItems,
                         QObject* parent = nullptr, std::function<void(const QString&)> modeRequest = {});

    const AutoGridSurvey::Params& params() const { return _params; }

    /// Wire seq of the return waypoint, the mission's last item
    int finalWireSeq() const { return _finalWireSeq; }

    /// Wait after the upload before set-current and Mission: PX4 rejects Mission until commander has seen the new
    /// mission as valid (~20 ms after the upload in the phase 5 ULog)
    static constexpr int kPostUploadSettleMsecs = 1000;
    /// Mission requests before giving up (with SetFlightModeState's timeout), kMissionSwitchRetryMsecs apart
    static constexpr int kMissionSwitchAttempts = 3;
    static constexpr int kMissionSwitchRetryMsecs = 2000;

signals:
    void gridComplete();

private:
    void _handleFlightModeChange(const QString& flightMode);

    AutoGridSurvey::Params _params;
    int _finalWireSeq = -1;
    bool _missionStarted = false;
    bool _completing = false;
    QString _lastFlightMode;
};
