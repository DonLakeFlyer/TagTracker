#include "TelemetryPairing.h"

#include <algorithm>
#include <optional>

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QSaveFile>
#include <QtCore/QtEndian>

#include "AppSettings.h"
#include "CustomLoggingCategory.h"
#include "PulseLogSidecar.h"

namespace TelemetryPairing {

namespace {

constexpr int TimestampBytes = 8;

struct Candidate
{
    QString path;
    QString name;
    qint64 size = 0;
    quint64 modifiedUsecs = 0;
    std::optional<quint64> startUsecs;
};

struct FolderRuns
{
    QStringList sidecarPaths;
    QStringList unpairedSidecarPaths;
    quint64 earliestStartUsecs = 0;
    quint64 latestStartUsecs = 0;
    bool anyVehicle = false;
};

quint64 usecsFromDateTime(const QDateTime& dateTime)
{
    return static_cast<quint64>(dateTime.toMSecsSinceEpoch()) * 1000;
}

// Same interpretation as LogReplayWorker::_parseTimestamp, including its fallback for byte-swapped logs
quint64 parseTimestamp(const uchar* bytes)
{
    const quint64 nowUsecs = usecsFromDateTime(QDateTime::currentDateTimeUtc());
    quint64 timestamp = qFromBigEndian<quint64>(bytes);
    if (timestamp > nowUsecs) {
        timestamp = qbswap(timestamp);
    }
    return timestamp;
}

QList<Candidate> listTelemetryFiles(const QString& telemetryDir)
{
    QList<Candidate> candidates;
    // AppSettings gives an empty path when the save location is unavailable, and QDir("") would
    // list the working directory instead
    if (telemetryDir.isEmpty()) {
        return candidates;
    }
    const QFileInfoList infos =
        QDir(telemetryDir)
            .entryInfoList({QStringLiteral("*.%1").arg(AppSettings::telemetryFileExtension)}, QDir::Files, QDir::Name);
    for (const QFileInfo& info : infos) {
        Candidate candidate;
        candidate.path = info.absoluteFilePath();
        candidate.name = info.fileName();
        candidate.size = info.size();
        candidate.modifiedUsecs = usecsFromDateTime(info.lastModified());
        candidates.append(candidate);
    }
    return candidates;
}

bool readFolderRuns(const QString& folderPath, FolderRuns& runs)
{
    const QDir folder(folderPath);
    const QStringList names = folder.entryList({QStringLiteral("Pulse-*.json")}, QDir::Files, QDir::Name);
    for (const QString& name : names) {
        const QString path = folder.filePath(name);
        QJsonObject sidecar;
        if (!PulseLogSidecar::read(path, sidecar)) {
            continue;
        }
        const QDateTime start = PulseLogSidecar::parseUtc(sidecar[PulseLogSidecar::keyStartUtc]);
        if (!start.isValid()) {
            continue;
        }
        const quint64 startUsecs = usecsFromDateTime(start);
        if (runs.sidecarPaths.isEmpty()) {
            runs.earliestStartUsecs = runs.latestStartUsecs = startUsecs;
        } else {
            runs.earliestStartUsecs = std::min(runs.earliestStartUsecs, startUsecs);
            runs.latestStartUsecs = std::max(runs.latestStartUsecs, startUsecs);
        }
        runs.sidecarPaths.append(path);
        if (!sidecar[PulseLogSidecar::keyVehicleId].isNull()) {
            runs.anyVehicle = true;
        }
        if (sidecar[PulseLogSidecar::keyTelemetryFile].toString().isEmpty()) {
            runs.unpairedSidecarPaths.append(path);
        }
    }
    return !runs.sidecarPaths.isEmpty();
}

bool covers(Candidate& candidate, const FolderRuns& runs)
{
    // QGroundControl writes the file in place until the recording stops, so its last modification
    // is the recording's end. No slack: a later connection's runs start after that last write, and
    // slack would pair one with this file when its own recording was not saved. Checked first
    // because it needs no read.
    if (candidate.modifiedUsecs < runs.latestStartUsecs) {
        return false;
    }
    if (!candidate.startUsecs) {
        candidate.startUsecs = readStartUsecs(candidate.path);
    }
    // No slack either: run and record timestamps share a clock and millisecond precision, and the
    // recording's first record is written before its vehicle exists, so before any of its runs
    return *candidate.startUsecs != 0 && *candidate.startUsecs <= runs.earliestStartUsecs;
}

bool sameContents(const QString& pathA, const QString& pathB)
{
    QFile fileA(pathA);
    QFile fileB(pathB);
    if (!fileA.open(QIODevice::ReadOnly) || !fileB.open(QIODevice::ReadOnly) || fileA.size() != fileB.size()) {
        return false;
    }
    constexpr qint64 ChunkBytes = 1024 * 1024;
    while (!fileA.atEnd()) {
        const QByteArray chunkA = fileA.read(ChunkBytes);
        if (chunkA.isEmpty() || chunkA != fileB.read(ChunkBytes)) {
            return false;
        }
    }
    return fileB.atEnd();
}

bool copyInto(const Candidate& candidate, const QString& folderPath)
{
    const QString destination = QDir(folderPath).filePath(candidate.name);
    if (QFileInfo::exists(destination) && sameContents(candidate.path, destination)) {
        return true;
    }

    // QSaveFile writes beside the destination and swaps it in only once complete, so a failed copy
    // leaves any existing file as it was. Where rename is impossible it writes in place instead; a
    // failed copy can then leave a partial file, which the next pairing pass finds different and replaces.
    QFile source(candidate.path);
    QSaveFile target(destination);
    target.setDirectWriteFallback(true);
    if (!source.open(QIODevice::ReadOnly) || !target.open(QIODevice::WriteOnly)) {
        qCWarning(CustomPluginLog) << "Unable to copy telemetry file" << candidate.path << "to" << destination;
        return false;
    }
    constexpr qint64 ChunkBytes = 1024 * 1024;
    while (!source.atEnd()) {
        const QByteArray chunk = source.read(ChunkBytes);
        if (chunk.isEmpty() || target.write(chunk) != chunk.size()) {
            target.cancelWriting();
            qCWarning(CustomPluginLog) << "Unable to copy telemetry file" << candidate.path << "to" << destination;
            return false;
        }
    }
    if (!target.commit()) {
        qCWarning(CustomPluginLog) << "Unable to copy telemetry file" << candidate.path << "to" << destination
                                   << target.errorString();
        return false;
    }
    return true;
}

Result pairFolderWith(const QString& folderPath, QList<Candidate>& telemetryFiles)
{
    FolderRuns runs;
    if (!readFolderRuns(folderPath, runs)) {
        return Result::NoSidecars;
    }
    if (runs.unpairedSidecarPaths.isEmpty()) {
        return Result::AlreadyPaired;
    }
    // With no vehicle connected there was no telemetry recording, so any file matching by time is another flight's
    if (!runs.anyVehicle) {
        qCDebug(CustomPluginLog) << "No vehicle was connected for" << folderPath;
        return Result::NoTelemetry;
    }

    QList<Candidate*> matches;
    for (Candidate& candidate : telemetryFiles) {
        if (covers(candidate, runs)) {
            matches.append(&candidate);
        }
    }

    if (matches.isEmpty()) {
        qCDebug(CustomPluginLog) << "No telemetry file covers" << folderPath;
        return Result::NoTelemetry;
    }

    // QGroundControl names a second recording started in the same second flight.1.tlog, so the
    // shortest name is the original. Alphabetical after that keeps the choice repeatable.
    std::sort(matches.begin(), matches.end(), [](const Candidate* a, const Candidate* b) {
        return a->name.size() != b->name.size() ? a->name.size() < b->name.size() : a->name < b->name;
    });

    // Recordings never overlap, so several matches are normally copies of one file. Only identical
    // bytes prove that. If they differ, naming either could be wrong, so name neither.
    const Candidate* first = matches.first();
    for (const Candidate* match : matches) {
        if (match == first) {
            continue;
        }
        if (match->size != first->size || *match->startUsecs != *first->startUsecs ||
            !sameContents(match->path, first->path)) {
            QStringList names;
            for (const Candidate* each : matches) {
                names.append(each->name);
            }
            qCWarning(CustomPluginLog) << "Several different telemetry files cover" << folderPath
                                       << "leaving it unpaired:" << names;
            return Result::Ambiguous;
        }
    }

    if (!copyInto(*first, folderPath)) {
        return Result::Error;
    }
    for (const QString& sidecarPath : runs.unpairedSidecarPaths) {
        if (!PulseLogSidecar::setValue(sidecarPath, PulseLogSidecar::keyTelemetryFile, first->name)) {
            return Result::Error;
        }
    }
    qCDebug(CustomPluginLog) << "Paired" << folderPath << "with" << first->name;
    return Result::Paired;
}

}  // namespace

quint64 readStartUsecs(const QString& telemetryPath)
{
    QFile file(telemetryPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return 0;
    }
    const QByteArray bytes = file.read(TimestampBytes);
    if (bytes.size() < TimestampBytes) {
        return 0;
    }
    return parseTimestamp(reinterpret_cast<const uchar*>(bytes.constData()));
}

Result pairFolder(const QString& folderPath, const QString& telemetryDir)
{
    QList<Candidate> telemetryFiles = listTelemetryFiles(telemetryDir);
    return pairFolderWith(folderPath, telemetryFiles);
}

Summary pairAll(const QString& logDir, const QString& telemetryDir, const QString& skipFolder)
{
    Summary summary;
    if (logDir.isEmpty()) {
        return summary;
    }
    QList<Candidate> telemetryFiles = listTelemetryFiles(telemetryDir);
    const QString skip = skipFolder.isEmpty() ? QString() : QDir(skipFolder).absolutePath();

    const QFileInfoList folders = QDir(logDir).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo& folder : folders) {
        if (folder.absoluteFilePath() == skip) {
            continue;
        }
        switch (pairFolderWith(folder.absoluteFilePath(), telemetryFiles)) {
            case Result::Paired:
                summary.paired++;
                break;
            case Result::NoTelemetry:
                summary.noTelemetry++;
                break;
            case Result::Ambiguous:
                summary.ambiguous++;
                break;
            case Result::Error:
                summary.errors++;
                break;
            case Result::AlreadyPaired:
            case Result::NoSidecars:
                break;
        }
    }
    return summary;
}

}  // namespace TelemetryPairing
