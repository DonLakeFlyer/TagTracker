#include "AutoGridTest.h"

#include <algorithm>
#include <cmath>

#include <QtCore/QElapsedTimer>
#include <QtCore/QPointer>
#include <QtCore/QScopeGuard>
#include <QtCore/QSet>
#include <QtStateMachine/QAbstractState>
#include <QtTest/QSignalSpy>

#include "AutoGridPreview.h"
#include "AutoGridStateMachine.h"
#include "CustomLoggingCategory.h"
#include "CustomPlugin.h"
#include "CustomSettings.h"
#include "Fact.h"
#include "MissionItem.h"
#include "MissionManager.h"
#include "MockLink.h"
#include "Vehicle.h"

namespace {

// Mission-position sentinels for _endOfMission rows, resolved against the plan
constexpr int kAtFinalItem = -10;
constexpr int kPastFinalItem = -11;
constexpr int kMidGridItem = 3;

CustomPlugin* autoGridTestPlugin()
{
    return qobject_cast<CustomPlugin*>(CustomPlugin::instance());
}

AutoGridSurvey::Params testGridParams(const QGeoCoordinate& origin)
{
    AutoGridSurvey::Params params;  // the settings' defaults
    params.origin = origin;
    params.headingDeg = 37.5;
    params.altitudeM = 30.0;
    return params;
}

/// The plan as the preview hands it to the machine, home item first. The caller owns the items.
QList<MissionItem*> autoGridTestPlanItems(const AutoGridSurvey::Params& params)
{
    const AutoGridSurveyBuilder builder(params);
    return builder.planItems();
}

int setModeRequestCount(MockLink* mockLink)
{
    return mockLink->receivedMavlinkMessageCount(MAVLINK_MSG_ID_SET_MODE) +
           mockLink->receivedMavCommandCount(MAV_CMD_DO_SET_MODE);
}

AutoGridPreview::Limits gridSettingsLimits(CustomSettings* settings)
{
    return AutoGridPreview::Limits{
        .widthMin = settings->gridWidth()->rawMin().toDouble(),
        .widthMax = settings->gridWidth()->rawMax().toDouble(),
        .depthMin = settings->gridDepth()->rawMin().toDouble(),
        .depthMax = settings->gridDepth()->rawMax().toDouble(),
        .spacingMin = settings->gridLaneSpacing()->rawMin().toDouble(),
        .spacingMax = settings->gridLaneSpacing()->rawMax().toDouble(),
    };
}

// MockLink delays its first GPS position, and the vehicle can finish connecting before it arrives
bool waitForPosition(Vehicle* vehicle)
{
    return QTest::qWaitFor([vehicle]() { return vehicle->coordinate().isValid(); }, 10000);
}

bool isMonitoringGrid(const AutoGridStateMachine* machine)
{
    const QSet<QAbstractState*> activeStates = machine->configuration();
    return std::any_of(activeStates.cbegin(), activeStates.cend(), [](const QAbstractState* state) {
        return state->objectName() == QStringLiteral("MonitorGrid");
    });
}

}  // namespace

void AutoGridTest::_takeoff()
{
    // Going airborne samples the GCS pressure sensor, which test hosts do not have
    ignoreLogMessage("Utilities.QGCSensors", QtWarningMsg, QRegularExpression(QStringLiteral("[Pp]ressure")));
    _vehicle->sendMavCommand(_vehicle->defaultComponentId(), MAV_CMD_NAV_TAKEOFF, true, 0, 0, 0, 0, 0, 0,
                             50.0f /* altitude */);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->airborne(), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->altitudeRelative()->rawValue().toDouble() > 10.0, 10000);
}

void AutoGridTest::_sendMissionCurrent(int wireSeq)
{
    mavlink_mission_current_t missionCurrent{};
    missionCurrent.seq = static_cast<uint16_t>(wireSeq);
    mavlink_message_t message;
    mavlink_msg_mission_current_encode_chan(static_cast<uint8_t>(_mockLink->vehicleId()), MAV_COMP_ID_AUTOPILOT1,
                                            _mockLink->outgoingMavlinkChannel(), &message, &missionCurrent);
    _mockLink->respondWithMavlinkMessage(message);
    QTRY_COMPARE_WITH_TIMEOUT(_vehicle->missionManager()->currentIndex(), wireSeq, 5000);
}

AutoGridStateMachine* AutoGridTest::_startMonitoringGrid()
{
    if (!waitForPosition(_vehicle)) {
        return nullptr;
    }
    const AutoGridSurvey::Params params = testGridParams(_vehicle->coordinate());
    const QList<MissionItem*> planItems = autoGridTestPlanItems(params);
    if (planItems.isEmpty()) {
        return nullptr;
    }

    // A machine that stops early deletes itself, so it is only reached through the QPointer
    QPointer<AutoGridStateMachine> machine = new AutoGridStateMachine(params, planItems, nullptr);
    machine->start();
    if (!QTest::qWaitFor([&machine]() { return !machine || isMonitoringGrid(machine); }, 20000) || !machine) {
        delete machine.data();
        return nullptr;
    }
    return machine.data();
}

void AutoGridTest::_settingsDefaults()
{
    CustomSettings* settings = autoGridTestPlugin()->customSettings();
    QVERIFY(settings);

    struct Expected
    {
        Fact* fact;
        double defaultValue;
        double min;
        double max;
    };

    const Expected expected[] = {
        {settings->gridWidth(), 100, 10, 500},           {settings->gridDepth(), 100, 10, 500},
        {settings->gridLaneSpacing(), 20, 2, 100},       {settings->gridCruiseSpeed(), 6, 1, 12},
        {settings->gridTurnaroundDistance(), 15, 0, 50},
    };
    for (const Expected& row : expected) {
        QVERIFY2(row.fact, "missing fact");
        QCOMPARE(row.fact->rawDefaultValue().toDouble(), row.defaultValue);
        QCOMPARE(row.fact->rawMin().toDouble(), row.min);
        QCOMPARE(row.fact->rawMax().toDouble(), row.max);
    }
    QCOMPARE(settings->gridStartSide()->rawDefaultValue().toUInt(), static_cast<uint>(CustomSettings::GridStartLeft));
    QCOMPARE(settings->gridStartSide()->enumStrings(), (QStringList{QStringLiteral("Left"), QStringLiteral("Right")}));
    QCOMPARE(settings->gridAlternateTransects()->rawDefaultValue().toBool(), true);
    // Change 9: lanes along the heading by default
    QCOMPARE(settings->gridLaneDirection()->rawDefaultValue().toUInt(),
             static_cast<uint>(CustomSettings::GridLanesAlong));
    QCOMPARE(settings->gridLaneDirection()->enumStrings(),
             (QStringList{QStringLiteral("Along heading"), QStringLiteral("Across heading")}));

    // The settings defaults are the builder's defaults (spec §14: 15 m turnaround, alternate transects on)
    const AutoGridSurvey::Params defaults;
    QCOMPARE(settings->gridWidth()->rawDefaultValue().toDouble(), defaults.widthM);
    QCOMPARE(settings->gridDepth()->rawDefaultValue().toDouble(), defaults.depthM);
    QCOMPARE(settings->gridLaneSpacing()->rawDefaultValue().toDouble(), defaults.spacingM);
    QCOMPARE(settings->gridCruiseSpeed()->rawDefaultValue().toDouble(), defaults.cruiseSpeedMS);
    QCOMPARE(settings->gridTurnaroundDistance()->rawDefaultValue().toDouble(), defaults.turnaroundM);
    QCOMPARE(settings->gridAlternateTransects()->rawDefaultValue().toBool(), defaults.alternateTransects);
    QCOMPARE(defaults.laneDirection, AutoGridSurvey::LaneDirection::Along);
    QVERIFY(!defaults.terrainFollow);
}

void AutoGridTest::_normalizeHeading_data()
{
    QTest::addColumn<double>("heading");
    QTest::addColumn<double>("expected");

    QTest::newRow("-0.4") << -0.4 << 359.6;
    QTest::newRow("360") << 360.0 << 0.0;
    QTest::newRow("0") << 0.0 << 0.0;
    QTest::newRow("359.9") << 359.9 << 359.9;
    QTest::newRow("725") << 725.0 << 5.0;
    QTest::newRow("-360") << -360.0 << 0.0;
    QTest::newRow("tiny negative") << -1e-15 << 0.0;
}

void AutoGridTest::_normalizeHeading()
{
    QFETCH(double, heading);
    QFETCH(double, expected);

    const double normalized = CustomPlugin::normalizeHeading(heading);
    QVERIFY((normalized >= 0.0) && (normalized < 360.0));
    QVERIFY2(std::abs(normalized - expected) < 1e-9, qPrintable(QString::number(normalized, 'g', 17)));
}

void AutoGridTest::_classifyFlightModeChange_data()
{
    QTest::addColumn<QString>("flightMode");
    QTest::addColumn<bool>("missionStarted");
    QTest::addColumn<bool>("atMissionEnd");
    QTest::addColumn<int>("expected");

    using Change = AutoGridStateMachine::ModeChange;
    const QString mission = QStringLiteral("Mission");
    const QString rtl = QStringLiteral("Safe Recovery");
    const QString hold = QStringLiteral("Hold");
    const QString position = QStringLiteral("Position");

    QTest::newRow("Mission before start") << mission << false << false << int(Change::Continue);
    QTest::newRow("Mission mid-grid") << mission << true << false << int(Change::Continue);
    QTest::newRow("Mission at end") << mission << true << true << int(Change::Continue);
    QTest::newRow("Hold at end") << hold << true << true << int(Change::Complete);
    QTest::newRow("Return at end") << rtl << true << true << int(Change::Cancel);
    QTest::newRow("Position at end") << position << true << true << int(Change::Cancel);
    QTest::newRow("Return mid-grid") << rtl << true << false << int(Change::Cancel);
    QTest::newRow("Hold mid-grid") << hold << true << false << int(Change::Cancel);
    QTest::newRow("Position mid-grid") << position << true << false << int(Change::Cancel);
    QTest::newRow("Land mid-grid") << QStringLiteral("Land") << true << false << int(Change::Cancel);
    // Before Mission is reached the current item is the previous mission's, so the end rule doesn't apply
    QTest::newRow("Hold before start") << hold << false << true << int(Change::Cancel);
    QTest::newRow("Position before start") << position << false << false << int(Change::Cancel);
}

void AutoGridTest::_classifyFlightModeChange()
{
    QFETCH(QString, flightMode);
    QFETCH(bool, missionStarted);
    QFETCH(bool, atMissionEnd);
    QFETCH(int, expected);

    const auto change = AutoGridStateMachine::classifyFlightModeChange(
        flightMode, missionStarted, atMissionEnd, QStringLiteral("Mission"), QStringLiteral("Hold"));
    QCOMPARE(int(change), expected);
}

void AutoGridTest::_isAtMissionEnd()
{
    for (const AutoGridSurvey::LaneDirection direction :
         {AutoGridSurvey::LaneDirection::Across, AutoGridSurvey::LaneDirection::Along}) {
        AutoGridSurvey::Params params;
        params.origin = QGeoCoordinate(47.0, 8.0);
        params.altitudeM = 30.0;
        params.laneDirection = direction;
        const QList<MissionItem*> planItems = autoGridTestPlanItems(params);
        const auto deleteItems = qScopeGuard([&planItems]() { qDeleteAll(planItems); });
        QVERIFY(planItems.count() > 3);

        // PX4 drops the home item, so the return waypoint is wire seq count - 2
        const int finalSeq = AutoGridSurveyBuilder::finalWireSeq(planItems);
        QCOMPARE(finalSeq, int(planItems.count()) - 2);
        QCOMPARE(planItems.last()->command(), MAV_CMD_NAV_WAYPOINT);

        QVERIFY(!AutoGridStateMachine::isAtMissionEnd(finalSeq, -1));
        QVERIFY(!AutoGridStateMachine::isAtMissionEnd(finalSeq, 0));
        QVERIFY(!AutoGridStateMachine::isAtMissionEnd(finalSeq, finalSeq - 1));
        // The first waypoint flown (across: the lead-in, Change 6; along: Survey's first) is not the end
        const auto first = std::find_if(planItems.cbegin() + 1, planItems.cend(),
                                        [](const MissionItem* item) { return item->command() < MAV_CMD_NAV_LAST; });
        QVERIFY(first != planItems.cend());
        const int firstWireSeq = (*first)->sequenceNumber() - 1;
        QVERIFY(firstWireSeq < finalSeq);
        QVERIFY(!AutoGridStateMachine::isAtMissionEnd(finalSeq, firstWireSeq));
        // The waypoint just before the return waypoint (across: the lead-out, Change 7; along: Survey's last) is not
        // the end either
        const MissionItem* const beforeReturn = planItems[planItems.count() - 2];
        QCOMPARE(beforeReturn->command(), MAV_CMD_NAV_WAYPOINT);
        const int beforeReturnWireSeq = beforeReturn->sequenceNumber() - 1;
        QCOMPARE(beforeReturnWireSeq, finalSeq - 1);
        QVERIFY(!AutoGridStateMachine::isAtMissionEnd(finalSeq, beforeReturnWireSeq));
        QCOMPARE(planItems.last()->sequenceNumber() - 1, finalSeq);
        QCOMPARE(planItems.last()->param5(), params.origin.latitude());
        QCOMPARE(planItems.last()->param6(), params.origin.longitude());
        QVERIFY(AutoGridStateMachine::isAtMissionEnd(finalSeq, finalSeq));
        QVERIFY(AutoGridStateMachine::isAtMissionEnd(finalSeq, finalSeq + 1));
        QVERIFY(!AutoGridStateMachine::isAtMissionEnd(-1, 100));
    }
}

void AutoGridTest::_latchParams()
{
    QVERIFY(waitForParametersReady());
    QVERIFY(waitForPosition(_vehicle));
    CustomPlugin* plugin = autoGridTestPlugin();
    _mockLink->setVehicleAttitudeOverrideDeg(0.0f, 0.0f, 200.7f);
    const auto restoreAttitude = qScopeGuard([this]() { _mockLink->clearVehicleAttitudeOverride(); });
    QTRY_VERIFY_WITH_TIMEOUT(std::abs(plugin->unroundedHeadingDeg(_vehicle) - 200.7) < 0.01, 5000);

    CustomSettings* settings = plugin->customSettings();
    const AutoGridSurvey::Params params =
        AutoGridStateMachine::latchParams(_vehicle, settings, plugin->unroundedHeadingDeg(_vehicle));

    QCOMPARE(params.origin, _vehicle->coordinate());
    QVERIFY(std::abs(params.headingDeg - 200.7) < 0.01);
    QCOMPARE(params.altitudeM, _vehicle->altitudeRelative()->rawValue().toDouble());
    QCOMPARE(params.altitudeAmslM, _vehicle->altitudeAMSL()->rawValue().toDouble());
    QVERIFY(!std::isfinite(params.heightAboveGroundM));
    QCOMPARE(params.widthM, settings->gridWidth()->rawValue().toDouble());
    QCOMPARE(params.depthM, settings->gridDepth()->rawValue().toDouble());
    QCOMPARE(params.spacingM, settings->gridLaneSpacing()->rawValue().toDouble());
    QCOMPARE(params.cruiseSpeedMS, settings->gridCruiseSpeed()->rawValue().toDouble());
    QCOMPARE(params.turnaroundM, settings->gridTurnaroundDistance()->rawValue().toDouble());
    QCOMPARE(params.alternateTransects, settings->gridAlternateTransects()->rawValue().toBool());
    QCOMPARE(params.startSide, AutoGridSurvey::StartSide::Left);
    QCOMPARE(params.laneDirection, AutoGridSurvey::LaneDirection::Along);
    QVERIFY(!params.terrainFollow);
    // PX4MockLink.params has MPC_XY_VEL_MAX 12
    QCOMPARE(params.maxSpeedMS, 12.0);

    settings->gridLaneDirection()->setRawValue(CustomSettings::GridLanesAcross);
    const auto restoreDirection = qScopeGuard(
        [settings]() { settings->gridLaneDirection()->setRawValue(settings->gridLaneDirection()->rawDefaultValue()); });
    QCOMPARE(AutoGridStateMachine::latchParams(_vehicle, settings, plugin->unroundedHeadingDeg(_vehicle)).laneDirection,
             AutoGridSurvey::LaneDirection::Across);
}

void AutoGridTest::_unroundedYaw()
{
    // Change 11: QGC's heading() Fact is the yaw truncated to whole degrees, for display. The grid latches the yaw
    // itself, worked out from ATTITUDE or ATTITUDE_QUATERNION as QGC does.
    const auto attitude = [](double yawDeg) {
        mavlink_message_t message{};
        (void) mavlink_msg_attitude_pack_chan(1, MAV_COMP_ID_AUTOPILOT1, 0, &message, 0, 0.0f, 0.0f,
                                              static_cast<float>(qDegreesToRadians(yawDeg)), 0.0f, 0.0f, 0.0f);
        return message;
    };
    const auto quaternion = [](double yawDeg) {
        float q[4];
        mavlink_euler_to_quaternion(0.0f, 0.0f, static_cast<float>(qDegreesToRadians(yawDeg)), q);
        const float reprOffset[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        mavlink_message_t message{};
        (void) mavlink_msg_attitude_quaternion_pack_chan(1, MAV_COMP_ID_AUTOPILOT1, 0, &message, 0, q[0], q[1], q[2],
                                                         q[3], 0.0f, 0.0f, 0.0f, reprOffset);
        return message;
    };
    for (const double yawDeg : {90.7, 359.6, 0.3, 180.0}) {
        QVERIFY2(std::abs(CustomPlugin::unroundedYawDeg(attitude(yawDeg)) - yawDeg) < 1e-3,
                 qPrintable(QString::number(yawDeg)));
        QVERIFY2(std::abs(CustomPlugin::unroundedYawDeg(quaternion(yawDeg)) - yawDeg) < 1e-3,
                 qPrintable(QString::number(yawDeg)));
    }
    // ATTITUDE gives −0.4° for 359.6°: normalised to [0, 360)
    QVERIFY(std::abs(CustomPlugin::unroundedYawDeg(attitude(-0.4)) - 359.6) < 1e-3);
    mavlink_message_t heartbeat{};
    (void) mavlink_msg_heartbeat_pack_chan(1, MAV_COMP_ID_AUTOPILOT1, 0, &heartbeat, MAV_TYPE_QUADROTOR,
                                           MAV_AUTOPILOT_PX4, 0, 0, MAV_STATE_ACTIVE);
    QVERIFY(std::isnan(CustomPlugin::unroundedYawDeg(heartbeat)));

    // The vehicle (MockLink sends ATTITUDE_QUATERNION): heading() says 90 and 359, the latch 90.7 and 359.6
    QVERIFY(waitForParametersReady());
    CustomPlugin* plugin = autoGridTestPlugin();
    CustomSettings* settings = plugin->customSettings();
    const auto restoreAttitude = qScopeGuard([this]() { _mockLink->clearVehicleAttitudeOverride(); });
    for (const double yawDeg : {90.7, 359.6}) {
        _mockLink->setVehicleAttitudeOverrideDeg(0.0f, 0.0f, static_cast<float>(yawDeg));
        QTRY_VERIFY_WITH_TIMEOUT(std::abs(plugin->unroundedHeadingDeg(_vehicle) - yawDeg) < 0.01, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(_vehicle->heading()->rawValue().toDouble(), std::floor(yawDeg), 5000);
        const AutoGridSurvey::Params params =
            AutoGridStateMachine::latchParams(_vehicle, settings, plugin->unroundedHeadingDeg(_vehicle));
        QVERIFY2(std::abs(params.headingDeg - yawDeg) < 0.01, qPrintable(QString::number(params.headingDeg)));
        // The log line T6's scripts read carries it to 0.01°
        QVERIFY(AutoGridStateMachine::logLine(params, 6, 28, QString())
                    .contains(QStringLiteral(" heading %1 ").arg(params.headingDeg, 0, 'f', 2)));
    }

    // As in QGC, once ATTITUDE_QUATERNION has arrived a plain ATTITUDE doesn't replace it
    mavlink_message_t other = attitude(10.0);
    other.sysid = static_cast<uint8_t>(_vehicle->id());
    other.compid = static_cast<uint8_t>(_vehicle->compId());
    (void) plugin->mavlinkMessage(_vehicle, nullptr, other);
    QVERIFY(std::abs(plugin->unroundedHeadingDeg(_vehicle) - 359.6) < 0.01);

    // No attitude yet: heading() as before, with a warning
    expectLogMessage(CustomPluginLog().categoryName(), QtWarningMsg,
                     QRegularExpression(QStringLiteral("no unrounded yaw from the vehicle yet")));
    const AutoGridSurvey::Params fallback = AutoGridStateMachine::latchParams(_vehicle, settings, qQNaN());
    verifyExpectedLogMessage();
    QCOMPARE(fallback.headingDeg, _vehicle->heading()->rawValue().toDouble());
    QVERIFY(std::isnan(plugin->unroundedHeadingDeg(nullptr)));
}

void AutoGridTest::_uploadsSetsCurrentAndStartsMission()
{
    _mockLink->clearReceivedMavlinkMessageCounts();
    _mockLink->clearReceivedMavCommandCounts();

    QPointer<AutoGridStateMachine> machine = _startMonitoringGrid();
    QVERIFY(machine);
    const auto cleanupMachine = qScopeGuard([&machine]() { delete machine.data(); });
    const QList<MissionItem*> expected = autoGridTestPlanItems(machine->params());
    const auto deleteExpected = qScopeGuard([&expected]() { qDeleteAll(expected); });
    const int wireCount = int(expected.count()) - 1;

    // The vehicle got exactly the plan's items, in order, without the home placeholder
    const QList<MissionItem*>& written = _vehicle->missionManager()->missionItems();
    QCOMPARE(written.count(), wireCount);
    for (qsizetype i = 0; i < written.count(); i++) {
        const MissionItem* want = expected[i + 1];
        const MissionItem* item = written[i];
        QCOMPARE(item->sequenceNumber(), int(i));
        QCOMPARE(item->command(), want->command());
        QCOMPARE(item->frame(), want->frame());
        QCOMPARE(item->param1(), want->param1());
        QCOMPARE(item->param2(), want->param2());
        QCOMPARE(item->param5(), want->param5());
        QCOMPARE(item->param6(), want->param6());
        QCOMPARE(item->param7(), want->param7());
    }
    // Ends at the origin, with no RTL
    QCOMPARE(written.last()->command(), MAV_CMD_NAV_WAYPOINT);
    QCOMPARE(written.last()->param5(), machine->params().origin.latitude());
    QCOMPARE(written.last()->param6(), machine->params().origin.longitude());
    QCOMPARE(machine->finalWireSeq(), wireCount - 1);
    for (const MissionItem* item : written) {
        QVERIFY(item->command() != MAV_CMD_NAV_RETURN_TO_LAUNCH);
    }
    QCOMPARE(_mockLink->receivedMavlinkMessageCount(MAVLINK_MSG_ID_MISSION_ITEM_INT), wireCount);
    mavlink_message_t message;
    QVERIFY(_mockLink->lastReceivedMavlinkMessage(MAVLINK_MSG_ID_MISSION_COUNT, message));
    QCOMPARE(int(mavlink_msg_mission_count_get_count(&message)), wireCount);

    // Wire item 0 made current: the command, or its MISSION_SET_CURRENT fallback when unsupported
    // (MockLink's PX4 gets the message: QGC treats the command as unsupported there)
    QTRY_VERIFY_WITH_TIMEOUT(_mockLink->receivedMavCommandCount(MAV_CMD_DO_SET_MISSION_CURRENT) +
                                     _mockLink->receivedMavlinkMessageCount(MAVLINK_MSG_ID_MISSION_SET_CURRENT) ==
                                 1,
                             15000);
    if (_mockLink->lastReceivedMavlinkMessage(MAVLINK_MSG_ID_MISSION_SET_CURRENT, message)) {
        QCOMPARE(int(mavlink_msg_mission_set_current_get_seq(&message)), 0);
    }

    QCOMPARE(_vehicle->flightMode(), _vehicle->missionFlightMode());
    QVERIFY(machine->inProgress());
}

void AutoGridTest::_endOfMission_data()
{
    QTest::addColumn<int>("currentItem");
    QTest::addColumn<QStringList>("flightModes");  // "hold" and "rtl" are the vehicle's own mode names
    QTest::addColumn<bool>("complete");

    QTest::newRow("Hold at the final waypoint") << kAtFinalItem << QStringList{"hold"} << true;
    QTest::newRow("Hold past the final waypoint") << kPastFinalItem << QStringList{"hold"} << true;
    QTest::newRow("Position at the final waypoint") << kAtFinalItem << QStringList{"Position"} << false;
    QTest::newRow("Return at the final waypoint") << kAtFinalItem << QStringList{"rtl"} << false;
    QTest::newRow("Position mid-grid") << kMidGridItem << QStringList{"Position"} << false;
    QTest::newRow("Hold mid-grid") << kMidGridItem << QStringList{"hold"} << false;
    QTest::newRow("Return mid-grid") << kMidGridItem << QStringList{"rtl"} << false;
}

void AutoGridTest::_endOfMission()
{
    QFETCH(int, currentItem);
    QFETCH(QStringList, flightModes);
    QFETCH(bool, complete);

    QPointer<AutoGridStateMachine> machine = _startMonitoringGrid();
    QVERIFY(machine);
    const auto cleanupMachine = qScopeGuard([&machine]() { delete machine.data(); });

    if (currentItem == kAtFinalItem) {
        currentItem = machine->finalWireSeq();
    } else if (currentItem == kPastFinalItem) {
        currentItem = machine->finalWireSeq() + 1;
    }
    _sendMissionCurrent(currentItem);

    QSignalSpy finishedSpy(machine.data(), &QStateMachine::finished);
    QSignalSpy stoppedSpy(machine.data(), &QStateMachine::stopped);
    for (const QString& flightMode : flightModes) {
        QVERIFY(machine);
        const QString mode = (flightMode == QStringLiteral("hold"))  ? _vehicle->pauseFlightMode()
                             : (flightMode == QStringLiteral("rtl")) ? _vehicle->rtlFlightMode()
                                                                     : flightMode;
        emit _vehicle->flightModeChanged(mode);
    }

    if (complete) {
        QTRY_VERIFY_WITH_TIMEOUT(!finishedSpy.isEmpty(), 5000);
        QVERIFY(stoppedSpy.isEmpty());
    } else {
        // A cancelled machine deletes itself
        QTRY_VERIFY_WITH_TIMEOUT(machine.isNull(), 5000);
        QVERIFY(finishedSpy.isEmpty());
    }
}

void AutoGridTest::_cancelSendsNothingMore()
{
    QPointer<AutoGridStateMachine> machine = _startMonitoringGrid();
    QVERIFY(machine);
    const auto cleanupMachine = qScopeGuard([&machine]() { delete machine.data(); });

    _mockLink->clearReceivedMavlinkMessageCounts();
    _mockLink->clearReceivedMavCommandCounts();

    emit _vehicle->flightModeChanged(QStringLiteral("Position"));
    QTRY_VERIFY_WITH_TIMEOUT(machine.isNull(), 5000);

    // A late mode report must not wake anything up either
    emit _vehicle->flightModeChanged(_vehicle->rtlFlightMode());

    QSignalSpy sendSpy(_vehicle->missionManager(), &MissionManager::sendComplete);
    QVERIFY(!sendSpy.wait(2000));

    QCOMPARE(_mockLink->receivedMavlinkMessageCount(MAVLINK_MSG_ID_SET_MODE), 0);
    QCOMPARE(_mockLink->receivedMavCommandCount(MAV_CMD_DO_SET_MODE), 0);
    QCOMPARE(_mockLink->receivedMavlinkMessageCount(MAVLINK_MSG_ID_MISSION_COUNT), 0);
    QCOMPARE(_mockLink->receivedMavlinkMessageCount(MAVLINK_MSG_ID_MISSION_ITEM_INT), 0);
    QCOMPARE(_mockLink->receivedMavlinkMessageCount(MAVLINK_MSG_ID_MISSION_SET_CURRENT), 0);
    QCOMPARE(_mockLink->receivedMavCommandCount(MAV_CMD_DO_SET_MISSION_CURRENT), 0);
    QCOMPARE(_mockLink->receivedMavCommandCount(MAV_CMD_NAV_RETURN_TO_LAUNCH), 0);
    QCOMPARE(_mockLink->receivedMavCommandCount(MAV_CMD_DO_REPOSITION), 0);
}

void AutoGridTest::_gridAndRotationExclusive()
{
    _takeoff();
    CustomPlugin* plugin = autoGridTestPlugin();
    QVERIFY(plugin);
    QVERIFY(!plugin->gridInProgress());
    QVERIFY(!plugin->rotationInProgress());

    // Grid first: every rotation entry point is refused
    QSignalSpy gridSpy(plugin, &CustomPlugin::gridInProgressChanged);
    plugin->startGridPreview();
    QVERIFY(plugin->gridPreview()->requestConfirm());
    plugin->startAutoGrid();
    QVERIFY(plugin->gridInProgress());
    QCOMPARE(gridSpy.count(), 1);

    expectAppMessage(QRegularExpression(QStringLiteral("A grid is in progress")));
    plugin->startRotation();
    verifyExpectedLogMessage();
    expectAppMessage(QRegularExpression(QStringLiteral("A grid is in progress")));
    plugin->calibrationSweep();
    verifyExpectedLogMessage();
    expectAppMessage(QRegularExpression(QStringLiteral("A grid is already in progress")));
    plugin->startAutoGrid();
    verifyExpectedLogMessage();
    QVERIFY(!plugin->rotationInProgress());

    // Let the grid reach Mission first. Cancelled during the upload, QGC's mission transfer would outlive the test,
    // and on a slow runner its unit-test ack timeout fails it in teardown.
    QTRY_COMPARE_WITH_TIMEOUT(_vehicle->flightMode(), _vehicle->missionFlightMode(), 15000);
    QVERIFY(!_vehicle->missionManager()->inProgress());

    // A pilot mode change ends the grid and frees the vehicle for a rotation
    emit _vehicle->flightModeChanged(QStringLiteral("Position"));
    QTRY_VERIFY_WITH_TIMEOUT(!plugin->gridInProgress(), 5000);

    // Rotation first: the grid is refused. The fixture has no tags, which the rotation's first states report.
    ignoreLogMessage(CustomPluginLog().categoryName(), QtWarningMsg, QRegularExpression(QStringLiteral("^No tags")));
    plugin->startRotation();
    QVERIFY(plugin->rotationInProgress());
    plugin->startGridPreview();
    QVERIFY(plugin->gridPreview()->requestConfirm());
    expectAppMessage(QRegularExpression(QStringLiteral("A rotation is in progress")));
    plugin->startAutoGrid();
    verifyExpectedLogMessage();
    QVERIFY(!plugin->gridInProgress());
    QVERIFY(!plugin->gridPreview()->active());

    plugin->pauseRotation();
    QTRY_VERIFY_WITH_TIMEOUT(!plugin->rotationInProgress(), 5000);
}

void AutoGridTest::_verifyUploadedGrid(const QList<MissionItem*>& previewed)
{
    // The preview hands over to QGC's own mission drawing once the upload completes
    AutoGridPreview* preview = autoGridTestPlugin()->gridPreview();
    QTRY_VERIFY_WITH_TIMEOUT(!preview->active(), 15000);

    const QList<MissionItem*>& written = _vehicle->missionManager()->missionItems();
    QCOMPARE(written.count(), previewed.count() - 1);
    for (qsizetype i = 0; i < written.count(); i++) {
        const MissionItem* expected = previewed[i + 1];
        QCOMPARE(written[i]->command(), expected->command());
        QCOMPARE(written[i]->frame(), expected->frame());
        QCOMPARE(written[i]->param1(), expected->param1());
        QCOMPARE(written[i]->param2(), expected->param2());
        QCOMPARE(written[i]->param5(), expected->param5());
        QCOMPARE(written[i]->param6(), expected->param6());
        QCOMPARE(written[i]->param7(), expected->param7());
    }
}

void AutoGridTest::_endGridByPilot()
{
    emit _vehicle->flightModeChanged(QStringLiteral("Position"));
    QTRY_VERIFY_WITH_TIMEOUT(!autoGridTestPlugin()->gridInProgress(), 5000);
}

void AutoGridTest::_previewLatchesAtTap()
{
    QVERIFY(waitForParametersReady());
    CustomPlugin* plugin = autoGridTestPlugin();
    CustomSettings* settings = plugin->customSettings();
    AutoGridPreview* preview = plugin->gridPreview();
    preview->clear();

    // On the ground the tap gives the reason, and no editor opens
    expectAppMessage(QRegularExpression(QStringLiteral("Can't start a grid: Vehicle must be flying")));
    plugin->startGridPreview();
    verifyExpectedLogMessage();
    QVERIFY(!preview->active());

    _takeoff();
    // Pinned, so that the yaw at the tap and at the check below are the same
    _mockLink->setVehicleAttitudeOverrideDeg(0.0f, 0.0f, 45.3f);
    const auto restoreAttitude = qScopeGuard([this]() { _mockLink->clearVehicleAttitudeOverride(); });
    QTRY_VERIFY_WITH_TIMEOUT(std::abs(plugin->unroundedHeadingDeg(_vehicle) - 45.3) < 0.01, 5000);
    plugin->startGridPreview();
    const AutoGridSurvey::Params expected =
        AutoGridStateMachine::latchParams(_vehicle, settings, plugin->unroundedHeadingDeg(_vehicle));
    QVERIFY(preview->editing());
    QVERIFY(preview->valid());
    QCOMPARE(preview->params().origin, expected.origin);
    QCOMPARE(preview->params().headingDeg, expected.headingDeg);
    QCOMPARE(preview->params().altitudeM, expected.altitudeM);
    QCOMPARE(preview->params().maxSpeedMS, 12.0);
    QCOMPARE(preview->width(), settings->gridWidth()->rawValue().toDouble());
    QCOMPARE(preview->depth(), settings->gridDepth()->rawValue().toDouble());
    QCOMPARE(preview->spacing(), settings->gridLaneSpacing()->rawValue().toDouble());
    QCOMPARE(preview->widthMax(), 500.0);
    QCOMPARE(preview->spacingMin(), 2.0);
    QVERIFY(!preview->terrainFollow());
    QVERIFY(preview->confirmMessage().startsWith(preview->summary() +
                                                 QStringLiteral(". The cell and the path back must be clear.")));
    // MockLink's controller isn't detecting
    QVERIFY(preview->confirmMessage().endsWith(QStringLiteral("\nWarning: detection is not running.")));

    // Edits are for this grid only: the settings keep their values, and the next tap starts from them again
    const double width = settings->gridWidth()->rawValue().toDouble();
    const double depth = settings->gridDepth()->rawValue().toDouble();
    const double spacing = settings->gridLaneSpacing()->rawValue().toDouble();
    QVERIFY(preview->lanesAlong());
    // Lanes along the heading: the width steps by two lane spacings (an even lane count), the depth (lane length) by
    // WIDTH_STEP_M, and a spacing change re-snaps the width to an odd number of spacings
    preview->adjustWidth(2);
    QCOMPARE(preview->width(), width + 2 * 2 * spacing);
    preview->adjustDepth(-1);
    QCOMPARE(preview->depth(), depth - AutoGridPreview::WIDTH_STEP_M);
    preview->adjustSpacing(1);
    QCOMPARE(preview->spacing(), spacing + AutoGridPreview::SPACING_STEP_M);
    QCOMPARE(std::fmod(preview->width() / preview->spacing(), 2.0), 1.0);
    // Across: the width steps by WIDTH_STEP_M, the depth by one lane spacing, and depth is re-snapped to whole lanes
    preview->setLanesAlong(false);
    QVERIFY(!preview->lanesAlong());
    QCOMPARE(std::fmod(preview->depth(), preview->spacing()), 0.0);
    const double acrossWidth = preview->width();
    preview->adjustWidth(1);
    QCOMPARE(preview->width(), acrossWidth + AutoGridPreview::WIDTH_STEP_M);
    QCOMPARE(settings->gridWidth()->rawValue().toDouble(), width);
    QCOMPARE(settings->gridDepth()->rawValue().toDouble(), depth);
    QCOMPARE(settings->gridLaneSpacing()->rawValue().toDouble(), spacing);
    QCOMPARE(settings->gridLaneDirection()->rawValue().toUInt(), static_cast<uint>(CustomSettings::GridLanesAlong));

    plugin->startGridPreview();
    QCOMPARE(preview->width(), width);
    QCOMPARE(preview->depth(), depth);
    QCOMPARE(preview->spacing(), spacing);
    QVERIFY(preview->lanesAlong());
    preview->clear();
}

void AutoGridTest::_confirmFliesLatchedPreview()
{
    QVERIFY(waitForParametersReady());
    _takeoff();
    CustomPlugin* plugin = autoGridTestPlugin();
    AutoGridPreview* preview = plugin->gridPreview();

    // Change 11: the tap latches the unrounded yaw, 90.7°, not QGC's whole-degree 90
    _mockLink->setVehicleAttitudeOverrideDeg(0.0f, 0.0f, 90.7f);
    const auto restoreAttitude = qScopeGuard([this]() { _mockLink->clearVehicleAttitudeOverride(); });
    QTRY_VERIFY_WITH_TIMEOUT(std::abs(plugin->unroundedHeadingDeg(_vehicle) - 90.7) < 0.01, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(_vehicle->heading()->rawValue().toDouble(), 90.0, 5000);

    plugin->startGridPreview();
    preview->adjustWidth(2);
    QVERIFY(preview->valid());
    QVERIFY(std::abs(preview->params().headingDeg - 90.7) < 0.01);
    const QList<MissionItem*> previewed = preview->planItems();
    const auto deletePreviewed = qScopeGuard([&previewed]() { qDeleteAll(previewed); });
    QVERIFY(preview->requestConfirm());

    // The vehicle turns before confirm: heading isn't checked, and the grid keeps the heading latched at tap
    _mockLink->setVehicleAttitudeOverrideDeg(0.0f, 0.0f, 180.5f);
    QTRY_COMPARE_WITH_TIMEOUT(_vehicle->heading()->rawValue().toDouble(), 180.0, 5000);

    plugin->startAutoGrid();
    QVERIFY(plugin->gridInProgress());
    QVERIFY(preview->confirmed());
    // Item for item the plan previewed at 90°, not one built at the 180° heading of confirm
    _verifyUploadedGrid(previewed);
    QTRY_COMPARE_WITH_TIMEOUT(_vehicle->flightMode(), _vehicle->missionFlightMode(), 15000);

    _endGridByPilot();
    QVERIFY(!preview->active());
}

void AutoGridTest::_movedGuardRefusesAndClears()
{
    QVERIFY(waitForParametersReady());
    _takeoff();
    CustomPlugin* plugin = autoGridTestPlugin();
    AutoGridPreview* preview = plugin->gridPreview();
    const AutoGridPreview::Limits limits = gridSettingsLimits(plugin->customSettings());

    // MockLink's vehicle can't be moved, so the tap is latched away from it instead
    plugin->startGridPreview();
    AutoGridSurvey::Params latched = preview->params();
    latched.origin = _vehicle->coordinate().atDistanceAndAzimuth(20.0, 45.0);
    preview->start(latched, limits);
    QVERIFY(preview->requestConfirm());

    _mockLink->clearReceivedMavlinkMessageCounts();
    expectAppMessage(QRegularExpression(QStringLiteral("Vehicle moved since the preview. Tap Grid again.")));
    plugin->startAutoGrid();
    verifyExpectedLogMessage();
    QVERIFY(!plugin->gridInProgress());
    QVERIFY(!preview->active());
    QCOMPARE(_mockLink->receivedMavlinkMessageCount(MAVLINK_MSG_ID_MISSION_COUNT), 0);

    // Within 10 m the grid starts, and flies the latched origin rather than the vehicle's position
    latched.origin = _vehicle->coordinate().atDistanceAndAzimuth(5.0, 45.0);
    preview->start(latched, limits);
    QVERIFY(preview->requestConfirm());
    const QList<MissionItem*> previewed = preview->planItems();
    const auto deletePreviewed = qScopeGuard([&previewed]() { qDeleteAll(previewed); });
    plugin->startAutoGrid();
    QVERIFY(plugin->gridInProgress());
    _verifyUploadedGrid(previewed);
    // The return waypoint is the latched origin
    const MissionItem* origin = _vehicle->missionManager()->missionItems().last();
    QCOMPARE(origin->param5(), latched.origin.latitude());
    QCOMPARE(origin->param6(), latched.origin.longitude());
    _endGridByPilot();
}

void AutoGridTest::_cancelClearsPreview()
{
    QVERIFY(waitForParametersReady());
    _takeoff();
    CustomPlugin* plugin = autoGridTestPlugin();
    AutoGridPreview* preview = plugin->gridPreview();

    // A confirm without Start grid (the editor still open) starts nothing
    _mockLink->clearReceivedMavlinkMessageCounts();
    plugin->startGridPreview();
    QVERIFY(preview->editing());
    expectAppMessage(QRegularExpression(QStringLiteral("No grid preview. Tap Grid again.")));
    plugin->startAutoGrid();
    verifyExpectedLogMessage();
    QVERIFY(!preview->active());

    // What the editor's Cancel, and a cancelled slider, do
    plugin->startGridPreview();
    QVERIFY(preview->requestConfirm());
    preview->clear();
    QVERIFY(!preview->active());
    QVERIFY(preview->path().isEmpty());

    // A confirm without a preview starts nothing
    expectAppMessage(QRegularExpression(QStringLiteral("No grid preview. Tap Grid again.")));
    plugin->startAutoGrid();
    verifyExpectedLogMessage();
    QVERIFY(!plugin->gridInProgress());
    QCOMPARE(_mockLink->receivedMavlinkMessageCount(MAVLINK_MSG_ID_MISSION_COUNT), 0);
    QCOMPARE(setModeRequestCount(_mockLink), 0);
}

void AutoGridTest::_missionSwitchRetried()
{
    _mockLink->clearReceivedMavlinkMessageCounts();
    _mockLink->clearReceivedMavCommandCounts();
    QVERIFY(waitForPosition(_vehicle));
    const AutoGridSurvey::Params params = testGridParams(_vehicle->coordinate());
    const QList<MissionItem*> planItems = autoGridTestPlanItems(params);
    QVERIFY(!planItems.isEmpty());

    QElapsedTimer sinceUpload;
    QList<qint64> requestMsecs;
    // The first request is lost, as when PX4 rejects Mission before commander has seen the new mission as valid
    auto modeRequest = [this, &sinceUpload, &requestMsecs](const QString& flightMode) {
        requestMsecs.append(sinceUpload.elapsed());
        if (requestMsecs.count() > 1) {
            _vehicle->setFlightMode(flightMode);
        }
    };
    QPointer<AutoGridStateMachine> machine = new AutoGridStateMachine(params, planItems, nullptr, modeRequest);
    const auto cleanupMachine = qScopeGuard([&machine]() { delete machine.data(); });
    connect(_vehicle->missionManager(), &MissionManager::sendComplete, machine.data(),
            [&sinceUpload]() { sinceUpload.start(); });
    machine->start();

    QTRY_VERIFY_WITH_TIMEOUT(machine && isMonitoringGrid(machine), 20000);
    QCOMPARE(requestMsecs.count(), 2);
    QCOMPARE(_vehicle->flightMode(), _vehicle->missionFlightMode());
    QCOMPARE(setModeRequestCount(_mockLink), 1);
    // Qt's default coarse timers may fire up to 5% early
    QVERIFY2(requestMsecs[0] >= AutoGridStateMachine::kPostUploadSettleMsecs * 0.95,
             qPrintable(QString::number(requestMsecs[0])));
    QVERIFY2(requestMsecs[1] - requestMsecs[0] >= AutoGridStateMachine::kMissionSwitchRetryMsecs * 0.95,
             qPrintable(QString::number(requestMsecs[1] - requestMsecs[0])));
}

void AutoGridTest::_pilotCancelStopsMissionRetries()
{
    _mockLink->clearReceivedMavlinkMessageCounts();
    _mockLink->clearReceivedMavCommandCounts();
    QVERIFY(waitForPosition(_vehicle));
    const AutoGridSurvey::Params params = testGridParams(_vehicle->coordinate());
    const QList<MissionItem*> planItems = autoGridTestPlanItems(params);
    QVERIFY(!planItems.isEmpty());

    // Every request is lost, so the machine would retry
    int requests = 0;
    QPointer<AutoGridStateMachine> machine =
        new AutoGridStateMachine(params, planItems, nullptr, [&requests](const QString&) { requests++; });
    const auto cleanupMachine = qScopeGuard([&machine]() { delete machine.data(); });
    machine->start();
    QTRY_COMPARE_WITH_TIMEOUT(requests, 1, 20000);

    emit _vehicle->flightModeChanged(QStringLiteral("Position"));
    // A cancelled machine deletes itself
    QTRY_VERIFY_WITH_TIMEOUT(!machine || !machine->inProgress(), 5000);
    // Past the remaining retries: none is sent
    QVERIFY(!QTest::qWaitFor([&requests]() { return requests > 1; }, AutoGridStateMachine::kMissionSwitchRetryMsecs *
                                                                         AutoGridStateMachine::kMissionSwitchAttempts));
    QCOMPARE(requests, 1);
    QCOMPARE(setModeRequestCount(_mockLink), 0);
}

UT_REGISTER_TEST(AutoGridTest, TestLabel::Unit)
