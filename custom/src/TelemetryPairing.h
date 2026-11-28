#pragma once

#include <QtCore/QString>
#include <QtCore/QtTypes>

/// Finds the telemetry file QGroundControl saved for a connection's log folder, copies it into
/// the folder, and names it in each pulse log sidecar there.
///
/// A telemetry file belongs to a folder when it started before the folder's first pulse detection
/// run and was still being written when its last run started. The start is the file's first record
/// timestamp, in UTC, not its name, which is only local time to the second. The end is the file's
/// last modification, because QGroundControl writes it in place until the recording stops. Stop
/// times of runs are not required to fall inside, because a run left going at disconnect stops
/// later. The original telemetry file stays where QGroundControl put it.
namespace TelemetryPairing {

enum class Result
{
    Paired,         ///< A telemetry file was copied in and the sidecars updated
    AlreadyPaired,  ///< Every sidecar already names its telemetry file
    NoTelemetry,    ///< No telemetry file covers the runs, e.g. the vehicle never armed
    Ambiguous,      ///< More than one different telemetry file covers the runs; none is named
    NoSidecars,     ///< Not a pulse log folder
    Error,
};

struct Summary
{
    int paired = 0;
    int noTelemetry = 0;
    int ambiguous = 0;
    int errors = 0;
};

/// Timestamp of the first record, in microseconds since the epoch, or 0 if unreadable
quint64 readStartUsecs(const QString& telemetryPath);

Result pairFolder(const QString& folderPath, const QString& telemetryDir);

/// Pairs every unpaired pulse log folder under logDir, except skipFolder (the one still receiving logs)
Summary pairAll(const QString& logDir, const QString& telemetryDir, const QString& skipFolder = QString());

}  // namespace TelemetryPairing
