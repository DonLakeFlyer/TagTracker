#pragma once

#include "VehicleTestManualConnect.h"

class PulseLogFolderTest : public VehicleTestManualConnect
{
    Q_OBJECT

private slots:
    void _sessionFolderNeverReused();
    void _twoRunsShareOneFolder();
    void _openRunSidecarHasNoStop();
    void _disconnectStartsNewFolder();
    void _disconnectClosesOpenLogs();
    void _rotationLogsNumberedPerFolder();
    void _noVehicleRunGetsOwnFolder();
    void _detectingHeartbeatResumesPulseLog();
};
