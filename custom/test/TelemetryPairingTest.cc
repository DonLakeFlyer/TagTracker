#include "TelemetryPairingTest.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QScopeGuard>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimeZone>
#include <QtCore/QtEndian>

#include "PulseLogSidecar.h"
#include "TelemetryPairing.h"

namespace {

constexpr quint64 UsecsPerMinute = 60ull * 1'000'000;

// A day ago, so no timestamp looks like it is from the future and gets byte-swapped
quint64 baseUsecs()
{
    static const quint64 base =
        static_cast<quint64>(QDateTime::currentDateTimeUtc().addDays(-1).toMSecsSinceEpoch()) * 1000;
    return base;
}

// A timestamp followed by a MAVLink 2 frame, as QGroundControl logs each message
QByteArray record(quint64 timestampUsecs)
{
    constexpr quint8 payloadLength = 9;
    QByteArray bytes(8, '\0');
    qToBigEndian(timestampUsecs, bytes.data());
    bytes.append(char(0xFD));
    bytes.append(char(payloadLength));
    bytes.append(char(0x00));
    bytes.append(QByteArray(7 + payloadLength + 2, 'b'));
    return bytes;
}

// One record a minute from start to end inclusive
QByteArray recording(quint64 startUsecs, quint64 endUsecs)
{
    QByteArray bytes;
    for (quint64 t = startUsecs; t <= endUsecs; t += UsecsPerMinute) {
        bytes.append(record(t));
    }
    return bytes;
}

bool writeFile(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

// A telemetry file as QGroundControl leaves it: last written when the recording ended
bool writeTelemetry(const QString& path, const QByteArray& bytes, quint64 endUsecs)
{
    if (!writeFile(path, bytes)) {
        return false;
    }
    QFile file(path);
    return file.open(QIODevice::ReadWrite) &&
           file.setFileTime(QDateTime::fromMSecsSinceEpoch(endUsecs / 1000, QTimeZone::UTC),
                            QFileDevice::FileModificationTime);
}

bool writeRecording(const QString& path, quint64 startUsecs, quint64 endUsecs)
{
    return writeTelemetry(path, recording(startUsecs, endUsecs), endUsecs);
}

// A connection folder as CSVLogManager leaves it, one pulse log and sidecar per run start
QString makeFolder(const QString& logDir, const QString& name, const QList<quint64>& runStartsUsecs, int vehicleId = 1)
{
    const QString folder = QDir(logDir).filePath(name);
    QDir().mkpath(folder);
    for (int i = 0; i < runStartsUsecs.count(); i++) {
        const QDateTime start = QDateTime::fromMSecsSinceEpoch(runStartsUsecs[i] / 1000, QTimeZone::UTC);
        const QString pulseLog = QStringLiteral("Pulse-%1.csv").arg(i);
        writeFile(QDir(folder).filePath(pulseLog), QByteArray());
        PulseLogSidecar::write(QDir(folder).filePath(QStringLiteral("Pulse-%1.json").arg(i)),
                               PulseLogSidecar::create(pulseLog, start, vehicleId, QStringLiteral("test")));
    }
    return folder;
}

QStringList telemetryNames(const QString& folder)
{
    QStringList names;
    for (const QString& sidecarName :
         QDir(folder).entryList({QStringLiteral("Pulse-*.json")}, QDir::Files, QDir::Name)) {
        QJsonObject sidecar;
        PulseLogSidecar::read(QDir(folder).filePath(sidecarName), sidecar);
        names.append(sidecar[PulseLogSidecar::keyTelemetryFile].toString());
    }
    return names;
}

QStringList tlogsIn(const QString& folder)
{
    return QDir(folder).entryList({QStringLiteral("*.tlog")}, QDir::Files, QDir::Name);
}

}  // namespace

void TelemetryPairingTest::_startIsFirstRecord()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const quint64 t = baseUsecs();

    const QString path = dir.filePath(QStringLiteral("flight.tlog"));
    QVERIFY(writeRecording(path, t, t + 10 * UsecsPerMinute));
    QCOMPARE(TelemetryPairing::readStartUsecs(path), t);

    // Cut off inside its first record, the start timestamp is still readable
    const QString cut = dir.filePath(QStringLiteral("cut.tlog"));
    QVERIFY(writeFile(cut, record(t).left(14)));
    QCOMPARE(TelemetryPairing::readStartUsecs(cut), t);

    const QString empty = dir.filePath(QStringLiteral("empty.tlog"));
    QVERIFY(writeFile(empty, QByteArray()));
    QCOMPARE(TelemetryPairing::readStartUsecs(empty), quint64(0));
}

void TelemetryPairingTest::_endIsLastWrite()
{
    QTemporaryDir telemetryDir;
    QTemporaryDir logDir;
    QVERIFY(telemetryDir.isValid() && logDir.isValid());
    const quint64 t = baseUsecs();

    // Started before the run, but last written before it started: an earlier connection's recording
    const QString path = telemetryDir.filePath(QStringLiteral("flight.tlog"));
    QVERIFY(writeRecording(path, t, t + 10 * UsecsPerMinute));
    const QString folder = makeFolder(logDir.path(), QStringLiteral("later"), {t + 20 * UsecsPerMinute});
    QCOMPARE(TelemetryPairing::pairFolder(folder, telemetryDir.path()), TelemetryPairing::Result::NoTelemetry);
    QVERIFY(tlogsIn(folder).isEmpty());

    // The same file still being written when the run started covers it
    QVERIFY(writeTelemetry(path, recording(t, t + 10 * UsecsPerMinute), t + 30 * UsecsPerMinute));
    QCOMPARE(TelemetryPairing::pairFolder(folder, telemetryDir.path()), TelemetryPairing::Result::Paired);
    QCOMPARE(tlogsIn(folder), QStringList({QStringLiteral("flight.tlog")}));
}

void TelemetryPairingTest::_rapidReconnectIsNotPaired()
{
    QTemporaryDir telemetryDir;
    QTemporaryDir logDir;
    QVERIFY(telemetryDir.isValid() && logDir.isValid());
    const quint64 t = baseUsecs();

    // The previous connection's recording, then a reconnect whose run starts 1.5 s after its last
    // write. The new connection's recording was not saved because the vehicle never armed.
    const quint64 end = t + 10 * UsecsPerMinute;
    QVERIFY(writeRecording(telemetryDir.filePath(QStringLiteral("previous.tlog")), t, end));
    const QString folder = makeFolder(logDir.path(), QStringLiteral("reconnect"), {end + 1'500'000});

    QCOMPARE(TelemetryPairing::pairFolder(folder, telemetryDir.path()), TelemetryPairing::Result::NoTelemetry);
    QVERIFY(tlogsIn(folder).isEmpty());
}

void TelemetryPairingTest::_followingConnectionIsNotPaired()
{
    QTemporaryDir telemetryDir;
    QTemporaryDir logDir;
    QVERIFY(telemetryDir.isValid() && logDir.isValid());
    const quint64 t = baseUsecs();

    // An unarmed run whose own recording was not saved. Only the next connection's recording
    // exists, starting 500 ms after the run.
    const QString folder = makeFolder(logDir.path(), QStringLiteral("unarmed"), {t});
    QVERIFY(writeRecording(telemetryDir.filePath(QStringLiteral("next.tlog")), t + 500'000, t + 10 * UsecsPerMinute));

    QCOMPARE(TelemetryPairing::pairFolder(folder, telemetryDir.path()), TelemetryPairing::Result::NoTelemetry);
    QVERIFY(tlogsIn(folder).isEmpty());
}

void TelemetryPairingTest::_pairsByContentNotName()
{
    QTemporaryDir telemetryDir;
    QTemporaryDir logDir;
    QVERIFY(telemetryDir.isValid() && logDir.isValid());
    const quint64 t = baseUsecs();

    // Names chosen so that sorting or parsing them as times would pick the wrong file
    QVERIFY(writeRecording(telemetryDir.filePath(QStringLiteral("a-earlier.tlog")), t - 120 * UsecsPerMinute,
                           t - 60 * UsecsPerMinute));
    const QByteArray ours = recording(t, t + 60 * UsecsPerMinute);
    QVERIFY(writeTelemetry(telemetryDir.filePath(QStringLiteral("z-ours.tlog")), ours, t + 60 * UsecsPerMinute));
    QVERIFY(writeRecording(telemetryDir.filePath(QStringLiteral("m-later.tlog")), t + 120 * UsecsPerMinute,
                           t + 180 * UsecsPerMinute));

    const QString folder =
        makeFolder(logDir.path(), QStringLiteral("flight"), {t + 10 * UsecsPerMinute, t + 30 * UsecsPerMinute});

    QCOMPARE(TelemetryPairing::pairFolder(folder, telemetryDir.path()), TelemetryPairing::Result::Paired);
    QCOMPARE(tlogsIn(folder), QStringList({QStringLiteral("z-ours.tlog")}));
    QCOMPARE(telemetryNames(folder), QStringList({QStringLiteral("z-ours.tlog"), QStringLiteral("z-ours.tlog")}));

    QFile copy(QDir(folder).filePath(QStringLiteral("z-ours.tlog")));
    QVERIFY(copy.open(QIODevice::ReadOnly));
    QCOMPARE(copy.readAll(), ours);
    QVERIFY(QFile::exists(telemetryDir.filePath(QStringLiteral("z-ours.tlog"))));
}

void TelemetryPairingTest::_groundTestLeavesTelemetryEmpty()
{
    QTemporaryDir telemetryDir;
    QTemporaryDir logDir;
    QVERIFY(telemetryDir.isValid() && logDir.isValid());
    const quint64 t = baseUsecs();

    // Only an earlier flight's file exists; this connection's was deleted because the vehicle never armed
    QVERIFY(writeRecording(telemetryDir.filePath(QStringLiteral("earlier.tlog")), t - 120 * UsecsPerMinute,
                           t - 60 * UsecsPerMinute));
    const QString folder = makeFolder(logDir.path(), QStringLiteral("ground"), {t + 5 * UsecsPerMinute});

    QCOMPARE(TelemetryPairing::pairFolder(folder, telemetryDir.path()), TelemetryPairing::Result::NoTelemetry);
    QVERIFY(tlogsIn(folder).isEmpty());
    QCOMPARE(telemetryNames(folder), QStringList({QString()}));
}

void TelemetryPairingTest::_twoFlightsOnOneRecording()
{
    QTemporaryDir telemetryDir;
    QTemporaryDir logDir;
    QVERIFY(telemetryDir.isValid() && logDir.isValid());
    const quint64 t = baseUsecs();

    // A battery swap without disconnecting: one recording spans both flights
    QVERIFY(writeRecording(telemetryDir.filePath(QStringLiteral("both.tlog")), t, t + 90 * UsecsPerMinute));
    const QString folder = makeFolder(logDir.path(), QStringLiteral("swap"),
                                      {t + 5 * UsecsPerMinute, t + 20 * UsecsPerMinute, t + 70 * UsecsPerMinute});

    QCOMPARE(TelemetryPairing::pairFolder(folder, telemetryDir.path()), TelemetryPairing::Result::Paired);
    QCOMPARE(tlogsIn(folder), QStringList({QStringLiteral("both.tlog")}));
    QCOMPARE(telemetryNames(folder), QStringList(3, QStringLiteral("both.tlog")));
}

void TelemetryPairingTest::_duplicateCopiesPairWithShortestName()
{
    QTemporaryDir telemetryDir;
    QTemporaryDir logDir;
    QVERIFY(telemetryDir.isValid() && logDir.isValid());
    const quint64 t = baseUsecs();

    // flight.1.tlog sorts first, but is QGroundControl's name for a second recording started in the same second
    const QByteArray bytes = recording(t, t + 60 * UsecsPerMinute);
    QVERIFY(writeTelemetry(telemetryDir.filePath(QStringLiteral("flight.tlog")), bytes, t + 60 * UsecsPerMinute));
    QVERIFY(writeTelemetry(telemetryDir.filePath(QStringLiteral("flight.1.tlog")), bytes, t + 60 * UsecsPerMinute));
    const QString folder = makeFolder(logDir.path(), QStringLiteral("dup"), {t + 10 * UsecsPerMinute});

    QCOMPARE(TelemetryPairing::pairFolder(folder, telemetryDir.path()), TelemetryPairing::Result::Paired);
    QCOMPARE(tlogsIn(folder), QStringList({QStringLiteral("flight.tlog")}));
    QCOMPARE(telemetryNames(folder), QStringList({QStringLiteral("flight.tlog")}));
}

void TelemetryPairingTest::_differentMatchesAreAmbiguous()
{
    QTemporaryDir telemetryDir;
    QTemporaryDir logDir;
    QVERIFY(telemetryDir.isValid() && logDir.isValid());
    const quint64 t = baseUsecs();

    QVERIFY(writeRecording(telemetryDir.filePath(QStringLiteral("one.tlog")), t, t + 60 * UsecsPerMinute));
    QVERIFY(writeRecording(telemetryDir.filePath(QStringLiteral("two.tlog")), t - 10 * UsecsPerMinute,
                           t + 120 * UsecsPerMinute));
    const QString folder = makeFolder(logDir.path(), QStringLiteral("ambiguous"), {t + 10 * UsecsPerMinute});

    expectLogMessage("CustomPluginLog", QtWarningMsg,
                     QRegularExpression(QStringLiteral("Several different telemetry files")));
    QCOMPARE(TelemetryPairing::pairFolder(folder, telemetryDir.path()), TelemetryPairing::Result::Ambiguous);
    verifyExpectedLogMessage();
    QVERIFY(tlogsIn(folder).isEmpty());
    QCOMPARE(telemetryNames(folder), QStringList({QString()}));
}

void TelemetryPairingTest::_sameSpanDifferentBytesIsAmbiguous()
{
    QTemporaryDir telemetryDir;
    QTemporaryDir logDir;
    QVERIFY(telemetryDir.isValid() && logDir.isValid());
    const quint64 t = baseUsecs();

    // Same size, start and end, but one payload byte differs
    const QByteArray bytes = recording(t, t + 60 * UsecsPerMinute);
    QByteArray altered = bytes;
    altered[20] = 'c';
    QVERIFY(writeTelemetry(telemetryDir.filePath(QStringLiteral("one.tlog")), bytes, t + 60 * UsecsPerMinute));
    QVERIFY(writeTelemetry(telemetryDir.filePath(QStringLiteral("two.tlog")), altered, t + 60 * UsecsPerMinute));
    const QString folder = makeFolder(logDir.path(), QStringLiteral("lookalike"), {t + 10 * UsecsPerMinute});

    expectLogMessage("CustomPluginLog", QtWarningMsg,
                     QRegularExpression(QStringLiteral("Several different telemetry files")));
    QCOMPARE(TelemetryPairing::pairFolder(folder, telemetryDir.path()), TelemetryPairing::Result::Ambiguous);
    verifyExpectedLogMessage();
    QVERIFY(tlogsIn(folder).isEmpty());
}

void TelemetryPairingTest::_replacesWrongCopyInFolder()
{
    QTemporaryDir telemetryDir;
    QTemporaryDir logDir;
    QVERIFY(telemetryDir.isValid() && logDir.isValid());
    const quint64 t = baseUsecs();

    const QByteArray bytes = recording(t, t + 60 * UsecsPerMinute);
    QVERIFY(writeTelemetry(telemetryDir.filePath(QStringLiteral("flight.tlog")), bytes, t + 60 * UsecsPerMinute));
    const QString folder = makeFolder(logDir.path(), QStringLiteral("stale"), {t + 10 * UsecsPerMinute});

    // A same-sized but different file already sits in the folder under the telemetry file's name
    QByteArray stale = bytes;
    stale[20] = 'c';
    QVERIFY(writeFile(QDir(folder).filePath(QStringLiteral("flight.tlog")), stale));

    QCOMPARE(TelemetryPairing::pairFolder(folder, telemetryDir.path()), TelemetryPairing::Result::Paired);
    QFile copy(QDir(folder).filePath(QStringLiteral("flight.tlog")));
    QVERIFY(copy.open(QIODevice::ReadOnly));
    QCOMPARE(copy.readAll(), bytes);
    // Pulse log, sidecar and the copy, with no staging file left behind
    QCOMPARE(QDir(folder).entryList(QDir::Files).count(), 3);
    QCOMPARE(telemetryNames(folder), QStringList({QStringLiteral("flight.tlog")}));
}

void TelemetryPairingTest::_pairAllSkipsOpenFolderAndRepeatsSafely()
{
    QTemporaryDir telemetryDir;
    QTemporaryDir logDir;
    QVERIFY(telemetryDir.isValid() && logDir.isValid());
    const quint64 t = baseUsecs();

    QVERIFY(writeRecording(telemetryDir.filePath(QStringLiteral("first.tlog")), t, t + 60 * UsecsPerMinute));
    QVERIFY(writeRecording(telemetryDir.filePath(QStringLiteral("second.tlog")), t + 120 * UsecsPerMinute,
                           t + 180 * UsecsPerMinute));
    const QString first = makeFolder(logDir.path(), QStringLiteral("first"), {t + 10 * UsecsPerMinute});
    const QString second = makeFolder(logDir.path(), QStringLiteral("second"), {t + 130 * UsecsPerMinute});
    const QString ground = makeFolder(logDir.path(), QStringLiteral("ground"), {t + 90 * UsecsPerMinute});
    QDir().mkpath(QDir(logDir.path()).filePath(QStringLiteral("not-a-pulse-folder")));

    TelemetryPairing::Summary summary = TelemetryPairing::pairAll(logDir.path(), telemetryDir.path(), second);
    QCOMPARE(summary.paired, 1);
    QCOMPARE(summary.noTelemetry, 1);
    QCOMPARE(tlogsIn(first), QStringList({QStringLiteral("first.tlog")}));
    QVERIFY(tlogsIn(second).isEmpty());
    QVERIFY(tlogsIn(ground).isEmpty());

    summary = TelemetryPairing::pairAll(logDir.path(), telemetryDir.path());
    QCOMPARE(summary.paired, 1);
    QCOMPARE(summary.noTelemetry, 1);
    QCOMPARE(tlogsIn(second), QStringList({QStringLiteral("second.tlog")}));

    // Everything paired stays paired and nothing is copied twice
    summary = TelemetryPairing::pairAll(logDir.path(), telemetryDir.path());
    QCOMPARE(summary.paired, 0);
    QCOMPARE(summary.noTelemetry, 1);
    QCOMPARE(tlogsIn(first), QStringList({QStringLiteral("first.tlog")}));
    QCOMPARE(telemetryNames(first), QStringList({QStringLiteral("first.tlog")}));
}

void TelemetryPairingTest::_pairAllIgnoresCompanionLogFolders()
{
    QTemporaryDir telemetryDir;
    QTemporaryDir logDir;
    QVERIFY(telemetryDir.isValid() && logDir.isValid());
    const quint64 t = baseUsecs();

    QVERIFY(writeRecording(telemetryDir.filePath(QStringLiteral("flight.tlog")), t, t + 60 * UsecsPerMinute));
    const QString flight = makeFolder(logDir.path(), QStringLiteral("flight"), {t + 10 * UsecsPerMinute});

    // Download Logs (WiFi) copies the companion computer's folders into the same log directory.
    // This one is from the same flight, so its times fall inside the telemetry file's span.
    const QString companion = QDir(logDir.path()).filePath(QStringLiteral("Logs-Detectors-2026-09-24_04-17-50"));
    QVERIFY(QDir().mkpath(companion));
    for (const QString& name : {QStringLiteral("MavlinkTagController.log"), QStringLiteral("detector_2.config"),
                                QStringLiteral("detector_2.log"), QStringLiteral("spectro_segment.2.1.csv"),
                                QStringLiteral("data_record.2.1.bin"), QStringLiteral("analysis.md")}) {
        QVERIFY(writeFile(QDir(companion).filePath(name), name.toUtf8()));
    }
    const auto snapshot = [&companion]() {
        QStringList entries;
        for (const QFileInfo& info :
             QDir(companion).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden, QDir::Name)) {
            entries.append(QStringLiteral("%1 %2 %3")
                               .arg(info.fileName())
                               .arg(info.size())
                               .arg(info.lastModified().toMSecsSinceEpoch()));
        }
        return entries;
    };
    const QStringList before = snapshot();

    const TelemetryPairing::Summary summary = TelemetryPairing::pairAll(logDir.path(), telemetryDir.path());
    QCOMPARE(summary.paired, 1);
    QCOMPARE(summary.noTelemetry, 0);
    QCOMPARE(summary.ambiguous, 0);
    QCOMPARE(summary.errors, 0);
    QCOMPARE(tlogsIn(flight), QStringList({QStringLiteral("flight.tlog")}));
    QCOMPARE(snapshot(), before);
}

void TelemetryPairingTest::_emptyPathsDoNotScanWorkingDirectory()
{
    QTemporaryDir workingDir;
    QTemporaryDir logDir;
    QVERIFY(workingDir.isValid() && logDir.isValid());
    const quint64 t = baseUsecs();

    // A telemetry file and a pulse log folder that would pair, both in the working directory
    QVERIFY(writeRecording(QDir(workingDir.path()).filePath(QStringLiteral("stray.tlog")), t, t + 60 * UsecsPerMinute));
    const QString strayFolder = makeFolder(workingDir.path(), QStringLiteral("stray"), {t + 10 * UsecsPerMinute});
    const QString folder = makeFolder(logDir.path(), QStringLiteral("flight"), {t + 10 * UsecsPerMinute});

    const QString previousDir = QDir::currentPath();
    QVERIFY(QDir::setCurrent(workingDir.path()));
    const auto restoreDir = qScopeGuard([&previousDir]() { (void) QDir::setCurrent(previousDir); });

    QCOMPARE(TelemetryPairing::pairFolder(folder, QString()), TelemetryPairing::Result::NoTelemetry);
    QVERIFY(tlogsIn(folder).isEmpty());

    const TelemetryPairing::Summary summary = TelemetryPairing::pairAll(QString(), workingDir.path());
    QCOMPARE(summary.paired + summary.noTelemetry + summary.ambiguous + summary.errors, 0);
    QVERIFY(tlogsIn(strayFolder).isEmpty());
    QCOMPARE(telemetryNames(strayFolder), QStringList({QString()}));
}

void TelemetryPairingTest::_noVehicleRunIsNotPaired()
{
    QTemporaryDir telemetryDir;
    QTemporaryDir logDir;
    QVERIFY(telemetryDir.isValid() && logDir.isValid());
    const quint64 t = baseUsecs();

    // A bench run with no vehicle, started while an earlier flight's recording was still ending
    QVERIFY(writeRecording(telemetryDir.filePath(QStringLiteral("flight.tlog")), t, t + 60 * UsecsPerMinute));
    const QString bench = makeFolder(logDir.path(), QStringLiteral("bench"), {t + 60 * UsecsPerMinute}, -1);

    QCOMPARE(TelemetryPairing::pairFolder(bench, telemetryDir.path()), TelemetryPairing::Result::NoTelemetry);
    QVERIFY(tlogsIn(bench).isEmpty());
    QCOMPARE(telemetryNames(bench), QStringList({QString()}));

    // One run with a vehicle is enough for the folder to have a recording
    const QString mixed = makeFolder(logDir.path(), QStringLiteral("mixed"), {t + 10 * UsecsPerMinute}, -1);
    PulseLogSidecar::write(
        QDir(mixed).filePath(QStringLiteral("Pulse-9.json")),
        PulseLogSidecar::create(QStringLiteral("Pulse-9.csv"),
                                QDateTime::fromMSecsSinceEpoch((t + 20 * UsecsPerMinute) / 1000, QTimeZone::UTC), 1,
                                QStringLiteral("test")));
    QCOMPARE(TelemetryPairing::pairFolder(mixed, telemetryDir.path()), TelemetryPairing::Result::Paired);
}

UT_REGISTER_TEST(TelemetryPairingTest, TestLabel::Unit)
