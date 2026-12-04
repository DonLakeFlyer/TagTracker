#include "CustomPlugin.h"
#include "CustomLoggingCategory.h"
#include "CustomSettings.h"
#include "TagDatabase.h"
#include "SendTagsState.h"
#include "CustomStateMachine.h"
#include "SendTunnelCommandState.h"
#include "PythonRotateAndCaptureState.h"
#include "TakeoffState.h"
#include "SetFlightModeState.h"
#include "StartDetectionState.h"
#include "StopDetectionState.h"
#include "YawSweepState.h"
#include "DelayState.h"
#include "FunctionState.h"
#include "SayState.h"
#include "RotationInfo.h"
#include "TelemetryPairing.h"
#include "AutoGridStateMachine.h"
#include "MissionManager.h"

#include "Vehicle.h"
#include "FirmwarePlugin.h"
#include "VehicleLinkManager.h"
#include "QGCApplication.h"
#include "AppMessages.h"
#include "SettingsManager.h"
#include "AppSettings.h"
#include "FlyViewSettings.h"
#include "TunnelProtocol.h"
#include "TunnelProtocolText.h"
#include "DetectorList.h"
#include "MultiVehicleManager.h"
#include "MAVLinkProtocol.h"
#include "AudioOutput.h"
#include "PulseMapItem.h"
#include "PulseRoseMapItem.h"
#include "QGCLoggingCategoryManager.h"
#include "QGCMath.h"

#include "LinkManager.h"
#include "UDPLink.h"

#include <QDebug>
#include <QtGui/QQuaternion>
#include <QPointF>
#include <QLineF>
#include <QQmlEngine>
#include <QtQml/QQmlApplicationEngine>
#include <QScreen>
#include <QtGui/QPixmap>
#include <QThread>
#include <QFinalState>
#include <algorithm>
#include <cstring>

using namespace TunnelProtocol;

Q_DECLARE_METATYPE(CustomPlugin::ControllerStatus)

Q_APPLICATION_STATIC(CustomPlugin, _corePluginInstance);

namespace {

bool _isVerboseTraffic(uint32_t command)
{
    switch (command) {
    case COMMAND_ID_HEARTBEAT:
    case COMMAND_ID_DETECTOR_HEARTBEAT:
        return true;
    case COMMAND_ID_OPERATION_PROGRESS:
        // OperationProgress logs the meaningful transitions; raw frames repeat about once a second
        return true;
    default:
        return false;
    }
}

}  // namespace

CustomPlugin::CustomPlugin(QObject* parent)
    : QGCCorePlugin         (parent)
    , _customOptions        (new CustomOptions(this))
    , _vehicleFrequency     (0)
    , _lastPulseSendIndex   (-1)
    , _missedPulseCount     (0)
{
    static_assert(TunnelProtocolValidateSizes, "TunnelProtocolValidateSizes failed");

    qmlRegisterUncreatableType<CustomPlugin>("QGroundControl", 1, 0, "CustomPlugin", "Reference only");

    _controllerHeartbeatTimer.setSingleShot(true);
    _controllerHeartbeatTimer.setInterval(6000);    // We should get heartbeats every 5 seconds

    connect(&_controllerHeartbeatTimer, &QTimer::timeout, this, &CustomPlugin::_controllerHeartbeatFailed);
    connect(this, &CustomPlugin::controllerStatusChanged, this,
            [this]() { _gridPreview.setDetectionRunning(_controllerStatus == ControllerStatusDetecting); });
}

CustomPlugin::~CustomPlugin()
{
    _csvLogManager.csvStopFullPulseLog();
    _csvLogManager.csvStopRotationPulseLog();
}

QGCCorePlugin *CustomPlugin::instance()
{
    return _corePluginInstance();
}

void CustomPlugin::init()
{
    QGCCorePlugin::init();

    // TagTracker logging is on by default; QGC only enables categories the user opted into.
    // Tests keep debug output off so strict log checking only sees warnings and above.
    if (!QGC::runningUnitTests()) {
        QGCLoggingCategoryManager::instance()->setCategoryEnabled(QString::fromLatin1(CustomPluginLog().categoryName()),
                                                                  true);
    }

    _csvLogManager.init();
    // QML UI tests call init() once per test on the same plugin. Queued so QGroundControl has finished
    // the telemetry file first: MAVLinkProtocol saves it from its own vehicleRemoved slot.
    connect(&_csvLogManager, &CSVLogManager::connectionFolderClosed, this, &CustomPlugin::_pairTelemetryForFolder,
            static_cast<Qt::ConnectionType>(Qt::QueuedConnection | Qt::UniqueConnection));
    connect(MultiVehicleManager::instance(), &MultiVehicleManager::vehicleAdded, this, &CustomPlugin::_vehicleAdded,
            Qt::UniqueConnection);
}

void CustomPlugin::_vehicleAdded()
{
    // A failed pulse log resume, e.g. with storage unavailable, is retried on a new connection
    _pulseLogResumeFailed = false;
}

void CustomPlugin::_pairTelemetryForFolder(const QString& folderPath)
{
    const TelemetryPairing::Result result =
        TelemetryPairing::pairFolder(folderPath, SettingsManager::instance()->appSettings()->telemetrySavePath());
    if (result == TelemetryPairing::Result::Ambiguous) {
        qgcApp()->showAppMessage(
            tr("Several telemetry files match log folder %1, so none was copied into it.").arg(folderPath));
    } else if (result == TelemetryPairing::Result::Error) {
        qgcApp()->showAppMessage(tr("Unable to copy the telemetry file into log folder %1.").arg(folderPath));
    }
}

void CustomPlugin::linkConfigurationsLoaded(LinkManager* linkManager)
{
#if defined(Q_OS_ANDROID)
    _addDefaultUdpLink(linkManager, QStringLiteral("Skydroid"), 14551, QStringLiteral("127.0.0.1"), 14552);
#elif defined(Q_OS_MACOS)
    _addDefaultUdpLink(linkManager, QStringLiteral("Controller WiFi"), 14551, QStringLiteral("raspberrypi.local"),
                       14550);
#else
    Q_UNUSED(linkManager);
#endif

    // QGroundControl calls this after deleting any unsaved recording a crash left behind,
    // so only saved telemetry files remain
    if (!qgcApp()->runningUnitTests() &&
        !SettingsManager::instance()->appSettings()->disableAllPersistence()->rawValue().toBool()) {
        const TelemetryPairing::Summary summary = TelemetryPairing::pairAll(
            _csvLogManager.logSavePath(), SettingsManager::instance()->appSettings()->telemetrySavePath(),
            _csvLogManager.connectionFolder());
        qCDebug(CustomPluginLog) << "Startup telemetry pairing: paired" << summary.paired << "unpaired"
                                 << summary.noTelemetry << "ambiguous" << summary.ambiguous << "errors"
                                 << summary.errors;
    }
}

void CustomPlugin::_addDefaultUdpLink(LinkManager* linkManager, const QString& name, quint16 localPort,
                                      const QString& hostName, quint16 hostPort)
{
    if (linkManager->containsConfiguration(name)) {
        qCDebug(CustomPluginLog) << "Default link already exists:" << name;
        return;
    }

    auto* udpConfig = new UDPConfiguration(name);
    udpConfig->setLocalPort(localPort);
    udpConfig->addHost(hostName, hostPort);
    (void) linkManager->addConfiguration(udpConfig);
    linkManager->saveLinkConfigurationList();

    qCDebug(CustomPluginLog) << "Added default link:" << name << "localPort:" << localPort << "hostName:" << hostName
                             << "hostPort:" << hostPort;
}

void CustomPlugin::registerCustomSettings(SettingsManager* settingsManager)
{
    // SettingsManager takes ownership; keep a raw pointer for the C++ side.
    _customSettings = new CustomSettings();
    settingsManager->registerCustomSettingsGroup(QStringLiteral("customSettings"), _customSettings);
    connect(_customSettings->controllerVerboseLogging(), &Fact::rawValueChanged, this, [this](const QVariant&) { _sendLogLevel(); });
}

TagDatabase* CustomPlugin::tagDatabase()
{
    return TagDatabase::instance();
}

const QVariantList& CustomPlugin::toolBarIndicators(void)
{
    _toolbarIndicators = QGCCorePlugin::toolBarIndicators();

    _toolbarIndicators.prepend(QVariant::fromValue(QUrl::fromUserInput("qrc:/qml/ControllerIndicator.qml")));
    return _toolbarIndicators;
}

QQmlApplicationEngine* CustomPlugin::createQmlApplicationEngine(QObject* parent)
{
    _qmlEngine = QGCCorePlugin::createQmlApplicationEngine(parent);

    _urlInterceptor = new CustomOverrideInterceptor();
    _qmlEngine->addUrlInterceptor(_urlInterceptor);

    return _qmlEngine;
}

void CustomPlugin::destroyQmlApplicationEngine(QQmlApplicationEngine* qmlEngine)
{
    if (qmlEngine && (qmlEngine == _qmlEngine)) {
        qmlEngine->removeUrlInterceptor(_urlInterceptor);
        delete _urlInterceptor;
        _urlInterceptor = nullptr;
        _qmlEngine = nullptr;
    }

    QGCCorePlugin::destroyQmlApplicationEngine(qmlEngine);
}

QUrl CustomOverrideInterceptor::intercept(const QUrl& url, QQmlAbstractUrlInterceptor::DataType type)
{
    switch (type) {
    case QQmlAbstractUrlInterceptor::QmlFile:
    case QQmlAbstractUrlInterceptor::UrlString:
        if (url.scheme() == QStringLiteral("qrc")) {
            const QString overrideRes = QStringLiteral(":/Custom%1").arg(url.path());
            if (QFile::exists(overrideRes)) {
                QUrl result;
                result.setScheme(QStringLiteral("qrc"));
                result.setPath(overrideRes.mid(1));
                return result;
            }
        }
        break;
    default:
        break;
    }

    return url;
}

bool CustomPlugin::mavlinkMessage(Vehicle *vehicle, LinkInterface *link, const mavlink_message_t &message)
{
    _recordUnroundedYaw(vehicle, message);

    if (message.msgid == MAVLINK_MSG_ID_TUNNEL) {
        mavlink_tunnel_t tunnel;

        mavlink_msg_tunnel_decode(&message, &tunnel);

        HeaderInfo_t header;
        memcpy(&header, tunnel.payload, sizeof(header));

        if (_isVerboseTraffic(header.command)) {
            qCDebug(CustomPluginVerboseLog).noquote() << TunnelProtocolText::formatMessage(
                TunnelProtocolText::Direction::Received, tunnel.payload, tunnel.payload_length);
        } else {
            qCDebug(CustomPluginLog).noquote() << TunnelProtocolText::formatMessage(
                TunnelProtocolText::Direction::Received, tunnel.payload, tunnel.payload_length);
        }

        switch (header.command) {
        case COMMAND_ID_PULSE:
            _handleUavrtPulse(vehicle, tunnel);
            return false;
        case COMMAND_ID_PYTHON_PULSE:
            _handlePythonPulse(tunnel);
            return false;
        case COMMAND_ID_DETECTOR_HEARTBEAT:
            _handleDetectorHeartbeat(tunnel);
            return false;
        case COMMAND_ID_HEARTBEAT:
            _handleTunnelHeartbeat(link, tunnel);
            return false;
        case COMMAND_ID_BEARING_RESULT:
            _handleBearingResult(tunnel);
            return false;
        case COMMAND_ID_COLLECTION_STATUS:
            _handleCollectionStatus(tunnel);
            return false;
        case COMMAND_ID_OPERATION_PROGRESS:
            _handleOperationProgress(tunnel);
            return false;
        }
    }

    return true;
}

void CustomPlugin::_handleOperationProgress(const mavlink_tunnel_t& tunnel)
{
    if (tunnel.payload_length != sizeof(OperationProgress_t)) {
        qCWarning(CustomPluginLog) << "Ignoring OPERATION_PROGRESS payload_length:" << tunnel.payload_length
                                   << "expected:" << sizeof(OperationProgress_t);
        return;
    }
    OperationProgress_t frame;
    memcpy(&frame, tunnel.payload, sizeof(frame));
    _operationProgress.handleFrame(frame);
}

void CustomPlugin::_handleDetectorHeartbeat(const mavlink_tunnel_t& tunnel)
{
    if (tunnel.payload_length != sizeof(DetectorHeartbeat_t)) {
        qCWarning(CustomPluginLog) << "Ignoring DETECTOR_HEARTBEAT payload_length:" << tunnel.payload_length
                                   << "expected:" << sizeof(DetectorHeartbeat_t);
        return;
    }
    DetectorHeartbeat_t heartbeat;
    memcpy(&heartbeat, tunnel.payload, sizeof(heartbeat));
    detectorList()->handleDetectorHeartbeat(heartbeat);
}

void CustomPlugin::_handleTunnelHeartbeat(const LinkInterface* link, const mavlink_tunnel_t& tunnel)
{
    if (tunnel.payload_length != sizeof(Heartbeat_t)) {
        if (_controllerProtocolVersion != 0) {
            _controllerProtocolVersion = 0;
            emit protocolCompatibilityChanged();
        }
        if (!_protocolMismatchReported) {
            _protocolMismatchReported = true;
            qCWarning(CustomPluginLog) << "HEARTBEAT does not contain a compatible protocol version payload_length:"
                                       << tunnel.payload_length
                                       << "expected:" << sizeof(Heartbeat_t);
            qgcApp()->showAppMessage(tr("Controller protocol is incompatible with this TagTracker build."));
        }
        return;
    }

    Heartbeat_t heartbeat {};

    memcpy(&heartbeat, tunnel.payload, sizeof(heartbeat));

    if (heartbeat.system_id != HEARTBEAT_SYSTEM_ID_MAVLINKCONTROLLER) {
        qCWarning(CustomPluginLog) << "Ignoring HEARTBEAT from unknown system_id:" << heartbeat.system_id;
        return;
    }

    const bool heartbeatWasLost = _controllerLostHeartbeat;
    if (_controllerProtocolVersion != heartbeat.protocol_version) {
        _controllerProtocolVersion = heartbeat.protocol_version;
        emit protocolCompatibilityChanged();
    }
    if (heartbeat.protocol_version != TUNNEL_PROTOCOL_VERSION) {
        if (!_protocolMismatchReported) {
            _protocolMismatchReported = true;
            qCWarning(CustomPluginLog) << "HEARTBEAT protocol_version mismatch expected:" << TUNNEL_PROTOCOL_VERSION
                                       << "actual:" << heartbeat.protocol_version;
            qgcApp()->showAppMessage(
                tr("Controller protocol mismatch. TagTracker expects version %1; controller reports version %2.")
                    .arg(TUNNEL_PROTOCOL_VERSION)
                    .arg(heartbeat.protocol_version));
        }
        return;
    }
    _protocolMismatchReported = false;
    _controllerLostHeartbeat = false;
    emit controllerLostHeartbeatChanged();
    if (heartbeatWasLost) {
        emit protocolCompatibilityChanged();
        _sendLogLevel();   // controller may have restarted with the default level
        _pulseLogResumeFailed = false;
    }
    _controllerHeartbeatTimer.start();
    if (_controllerStatus != heartbeat.status) {
        // A controller that restarted inside the watchdog window shows up only as a drop back to idle
        const bool restartedToIdle = heartbeat.status == HEARTBEAT_STATUS_IDLE && !heartbeatWasLost;
        _controllerStatus = (ControllerStatus)heartbeat.status;
        _pulseLogResumeFailed = false;
        if (_controllerStatus != ControllerStatusDetecting) {
            _stopDetectionRequested = false;
        }
        emit controllerStatusChanged();
        if (restartedToIdle) {
            _sendLogLevel();
        }
        if (_controllerStatus == ControllerStatusDetecting) {
            _detectionStartRequested = false;
            if (_stopDetectionPending) {
                _stopDetectionPending = false;
                qCDebug(CustomPluginLog) << "Vehicle disarmed during detection start, stopping now that controller is detecting";
                stopDetection();
            }
        }
    }
    // A sweep's stop can be lost with the link, and nothing else ends a recording
    if (_controllerStatus == ControllerStatusRecording && !_rotationInProgress
        && (!_orphanRecordingStopTimer.isValid() || _orphanRecordingStopTimer.elapsed() > kOrphanRecordingStopIntervalMSecs)) {
        _orphanRecordingStopTimer.start();
        qCWarning(CustomPluginLog) << "Controller is recording with no calibration sweep running, stopping it";
        StopIqRecording_t stop {};
        stop.header.command    = COMMAND_ID_STOP_IQ_RECORDING;
        stop.header.request_id = SendTunnelCommandState::nextRequestId();
        _sendTunnelFrame(&stop, sizeof(stop));
    }
    _setControllerCpuThrottle(heartbeat.cpu_throttle_flags, heartbeat.cpu_throttle_since_boot_flags);
    // Every heartbeat, because after a reconnect the status stays Detecting throughout. Not for a
    // replayed flight: its pulses are history and a log opened now could not pair with its telemetry.
    if (!link || !link->isLogReplay()) {
        _resumePulseLogIfNeeded();
    }
}

void CustomPlugin::_resumePulseLogIfNeeded()
{
    // A disconnect closes the pulse log, and a lost Start Detection reply never opens one, yet the
    // controller keeps detecting and every pulse would be dropped. Survey detection only: Python
    // modes start and stop detection per slice. A start in progress opens its own log, and a
    // requested stop must not be undone by a heartbeat sent before the controller acted on it.
    if (isPythonMode() || _controllerStatus != ControllerStatusDetecting || _startDetectionRunning ||
        _stopDetectionRequested || _pulseLogResumeFailed || _csvLogManager.fullPulseLogOpen() ||
        !MultiVehicleManager::instance()->activeVehicle()) {
        return;
    }

    qCDebug(CustomPluginLog) << "Controller is detecting with no pulse log open, starting one";
    _csvLogManager.csvStartFullPulseLog();
    if (!_csvLogManager.fullPulseLogOpen()) {
        // csvStartFullPulseLog has said why; do not repeat it every heartbeat
        _pulseLogResumeFailed = true;
        return;
    }
    // A reconnected vehicle is a new Vehicle, so the disarm stop from startDetection is not wired to it
    connect(MultiVehicleManager::instance()->activeVehicle(), &Vehicle::armedChanged, this, &CustomPlugin::_stopDetectionOnDisarmed, Qt::UniqueConnection);
    qgcApp()->showAppMessage(tr("Detection is running but pulse logging had stopped. A new pulse log has started."));
}

void CustomPlugin::_handleUavrtPulse(Vehicle* vehicle, const mavlink_tunnel_t& tunnel)
{
    if (tunnel.payload_length != sizeof(PulseInfo_t)) {
        qCWarning(CustomPluginLog) << "Ignoring PULSE payload_length:" << tunnel.payload_length
                                   << "expected:" << sizeof(PulseInfo_t);
        return;
    }
    if (isPythonMode()) {
        // A detector left running from the previous mode reports every cycle; warn once
        if (!_uavrtWrongModeReported) {
            _uavrtWrongModeReported = true;
            qCWarning(CustomPluginLog) << "Ignoring PULSE: flight mode is not Survey Detection";
        }
        return;
    }
    _uavrtWrongModeReported = false;

    PulseInfo_t pulseInfo;
    memcpy(&pulseInfo, tunnel.payload, sizeof(pulseInfo));

    // uavrt reports rate B on tag_id + 1
    if (!TagDatabase::instance()->findTagInfo(pulseInfo.tag_id - (pulseInfo.tag_id % 2))) {
        qCWarning(CustomPluginLog) << "Ignoring PULSE for unknown tag_id:" << pulseInfo.tag_id;
        return;
    }

    detectorList()->handleUavrtPulse(pulseInfo);

    if (!pulseInfo.confirmed_status) {
        return;
    }

    _csvLogManager.csvLogPulse(pulseInfo);
    _updateSNRRange(pulseInfo.snr);

    if (pulseInfo.snr != 0) {
        double antennaHeading = -1;
        if (_customSettings->antennaType()->rawValue().toInt() == CustomSettings::DirectionalAntenna) {
            double antennaOffset = _customSettings->antennaOffset()->rawValue().toDouble();
            double vehicleHeading = vehicle->heading()->rawValue().toDouble();
            antennaHeading = fmod(vehicleHeading + antennaOffset + 360.0, 360.0);
            qCDebug(CustomPluginLog) << "vehicleHeading:" << vehicleHeading
                                     << "antennaHeading:" << antennaHeading;
        }

        QUrl url = QUrl::fromUserInput("qrc:/qml/PulseMapItem.qml");
        PulseMapItem* mapItem = new PulseMapItem(url, QGeoCoordinate(pulseInfo.latitude, pulseInfo.longitude), pulseInfo.tag_id, _useSNRForPulseStrength() ? pulseInfo.snr : pulseInfo.stft_score, antennaHeading, this);
        _customMapItems.append(mapItem);
    }
}

void CustomPlugin::_handlePythonPulse(const mavlink_tunnel_t& tunnel)
{
    if (tunnel.payload_length != sizeof(PythonPulseInfo_t)) {
        qCWarning(CustomPluginLog) << "Ignoring PYTHON_PULSE payload_length:" << tunnel.payload_length
                                   << "expected:" << sizeof(PythonPulseInfo_t);
        return;
    }
    if (!isPythonMode()) {
        if (!_pythonWrongModeReported) {
            _pythonWrongModeReported = true;
            qCWarning(CustomPluginLog) << "Ignoring PYTHON_PULSE: flight mode is Survey Detection";
        }
        return;
    }
    _pythonWrongModeReported = false;

    PythonPulseInfo_t pulseInfo;
    memcpy(&pulseInfo, tunnel.payload, sizeof(pulseInfo));

    if (pulseInfo.collection_id != _activeCollectionId) {
        qCWarning(CustomPluginLog) << "Ignoring stale PYTHON_PULSE collection_id:" << pulseInfo.collection_id
                                   << "slice_id:" << pulseInfo.slice_id
                                   << "active collection_id:" << _activeCollectionId;
        return;
    }
    if (!TagDatabase::instance()->findTagInfo(pulseInfo.tag_id)) {
        qCWarning(CustomPluginLog) << "Ignoring PYTHON_PULSE for unknown tag_id:" << pulseInfo.tag_id;
        return;
    }

    // During a rotation a no-detection is a heading's final verdict, not the
    // live detector state; it only updates the rose.
    if (!(_activeRotation && pulseInfo.detection_status == kNoPulseDetectionStatus)) {
        detectorList()->handlePythonPulse(pulseInfo);
    }

    if (_activeRotation) {
        // Low-confidence reports paint orange; no-detections clear the tag's value on that heading
        if (auto* rotationInfo = _currentRotationInfo()) {
            rotationInfo->pulseReceived(pulseInfo);
        } else {
            qCWarning(CustomPluginLog) << "No rotation info available";
        }
    }

    emit pythonDetectorResultReceived(pulseInfo.tag_id);

    if (pulseInfo.confirmed_status) {
        _csvLogManager.csvLogPythonPulse(pulseInfo);
        _updateSNRRange(pulseInfo.snr);
    }
}

void CustomPlugin::_updateSNRRange(double snr)
{
    if (qIsNaN(_minSNR) || snr < _minSNR) {
        _minSNR = snr;
        emit minSNRChanged(_minSNR);
    }
    if (qIsNaN(_maxSNR) || snr > _maxSNR) {
        _maxSNR = snr;
        emit maxSNRChanged(_maxSNR);
    }
}

void CustomPlugin::autoDetection()
{
    qCDebug(CustomPluginLog) << "Auto detection requested";

    if (!_validateVehicleAvailable()) {
        return;
    }
    if (_rotationInProgress) {
        qgcApp()->showAppMessage(tr("A rotation is already in progress"));
        return;
    }
    if (!_validateNoGridInProgress()) {
        return;
    }
    if (!_validatePythonCollectionAllowed()) {
        return;
    }
    if (!_validateAtLeastOneTagSelected()) {
        return;
    }

    // We always stop detection on disarm
    connect(MultiVehicleManager::instance()->activeVehicle(), &Vehicle::armedChanged, this, &CustomPlugin::_stopDetectionOnDisarmed, Qt::UniqueConnection);

    auto stateMachine = new CustomStateMachine("Auto Detection", this);
    // A pilot mode change at any point, including during takeoff, ends the machine
    stateMachine->setEventMode(CustomStateMachine::CancelOnFlightModeChange);
    stateMachine->setAllowedFlightMode(MultiVehicleManager::instance()->activeVehicle()->firmwarePlugin()->takeOffFlightMode());

    AirspyStatusInfo_t airspyStatusInfo;
    memset(&airspyStatusInfo, 0, sizeof(airspyStatusInfo));
    airspyStatusInfo.header.command = COMMAND_ID_AIRSPY_STATUS;

    auto announceAutoStartState = new SayState("AnnounceAuto", stateMachine, "Starting auto detection");
    auto airspyStatusState      = new SendTunnelCommandState("AirspyStatusCheck", stateMachine, reinterpret_cast<uint8_t*>(&airspyStatusInfo), sizeof(airspyStatusInfo));
    auto takeoffState           = new TakeoffState(stateMachine, _customSettings->takeoffAltitude()->rawValue().toDouble());
    auto eventModeRTLState      = new FunctionState("eventModeRTLState", stateMachine, [stateMachine] () {
        stateMachine->setAllowedFlightMode(QString());
        stateMachine->setEventMode(CustomStateMachine::CancelOnFlightModeChange | CustomStateMachine::RTLOnError);
    });
    // Python collections start/stop their own detection per slice
    auto startDetectionState    = new StartDetectionState(stateMachine, false /* sendCommand */);
    auto stopDetectionState     = new StopDetectionState(stateMachine, false /* sendCommand */);
    auto rotateAndCaptureState  = new PythonRotateAndCaptureState(stateMachine);
    auto announceAutoEndState   = new SayState("AnnounceAutoEnd", stateMachine, "Auto detection complete. Returning");
    auto stillInHold            = [stateMachine] () { Vehicle* vehicle = stateMachine->vehicle(); return vehicle && vehicle->flightMode() == holdFlightMode(vehicle); };
    // From here only our own RTL is exempt from the pilot mode change cancel
    auto allowRTLState          = new FunctionState("AllowRTL", stateMachine, [stateMachine] () {
        Vehicle* vehicle = stateMachine->vehicle();
        if (!vehicle) {
            return;
        }
        stateMachine->setAllowedFlightMode(vehicle->rtlFlightMode());
        stateMachine->setEventMode(CustomStateMachine::CancelOnFlightModeChange);
    });
    auto rtlState               = new SetFlightModeState(stateMachine, MultiVehicleManager::instance()->activeVehicle()->rtlFlightMode());
    auto finalState             = new QFinalState(stateMachine);

    // Transitions
    announceAutoStartState->addTransition   (announceAutoStartState,    &SayState::advance,       airspyStatusState);
    airspyStatusState->addTransition        (airspyStatusState,         &SendTunnelCommandState::commandSucceeded, startDetectionState);
    startDetectionState->addTransition      (startDetectionState,       &CustomState::finished,             takeoffState);
    takeoffState->addTransition             (takeoffState,              &TakeoffState::takeoffComplete,     eventModeRTLState);
    eventModeRTLState->addTransition        (eventModeRTLState,         &FunctionState::advance,  rotateAndCaptureState);
    rotateAndCaptureState->addTransition    (rotateAndCaptureState,     &QState::finished,                  stopDetectionState);
    stopDetectionState->addTransition       (stopDetectionState,        &CustomState::finished,             announceAutoEndState);
    // Never RTL over a pilot who has taken over. The guarded transition is tried first.
    stateMachine->addGuardedTransition      (announceAutoEndState,      &SayState::advance,       allowRTLState, stillInHold);
    announceAutoEndState->addTransition     (announceAutoEndState,      &SayState::advance,       finalState);
    allowRTLState->addTransition            (allowRTLState,             &FunctionState::advance,  rtlState);
    rtlState->addTransition                 (rtlState,                  &SetFlightModeState::flightModeChanged, finalState);

    stateMachine->registerStopHandler([this]() { _sendStopDetectionDirect(); });

    stateMachine->setInitialState(announceAutoStartState);
    _startRotationMachine(stateMachine);
}

void CustomPlugin::startRotation(void)
{
    qCDebug(CustomPluginLog) << "Rotation requested";

    if (!_validateVehicleAvailable()) {
        return;
    }
    if (_rotationInProgress) {
        qgcApp()->showAppMessage(tr("A rotation is already in progress"));
        return;
    }
    if (!_validateNoGridInProgress()) {
        return;
    }
    if (!_validatePythonCollectionAllowed()) {
        return;
    }

    auto stateMachine = new CustomStateMachine("Start Rotation", this);
    stateMachine->setEventMode(CustomStateMachine::CancelOnFlightModeChange);

    // Python collections start/stop their own detection per slice
    auto startDetectionState    = new StartDetectionState(stateMachine, false /* sendCommand */);
    auto stopDetectionState     = new StopDetectionState(stateMachine, false /* sendCommand */);
    auto rotateState            = new PythonRotateAndCaptureState(stateMachine);
    auto finalState             = new QFinalState(stateMachine);

    startDetectionState->addTransition(startDetectionState, &CustomState::finished, rotateState);
    rotateState->addTransition(rotateState, &QState::finished, stopDetectionState);
    stopDetectionState->addTransition(stopDetectionState, &CustomState::finished, finalState);

    stateMachine->registerStopHandler([this]() { _sendStopDetectionDirect(); });

    stateMachine->setInitialState(startDetectionState);

    _startRotationMachine(stateMachine);
}

void CustomPlugin::pauseRotation(void)
{
    if (!_validateVehicleAvailable()) {
        return;
    }

    // Cancel first so the machine can't treat the Hold as takeoff complete or RTL on its own
    if (_rotationMachine) {
        _rotationMachine->cancel();
    }
    MultiVehicleManager::instance()->activeVehicle()->pauseVehicle();
}

void CustomPlugin::calibrationSweep(void)
{
    qCDebug(CustomPluginLog) << "Calibration sweep requested";

    if (!_validateVehicleAvailable()) {
        return;
    }
    if (!MultiVehicleManager::instance()->activeVehicle()->airborne()) {
        qgcApp()->showAppMessage(tr("Vehicle must be flying for a calibration sweep"));
        return;
    }
    if (_rotationInProgress) {
        qgcApp()->showAppMessage(tr("A rotation is already in progress"));
        return;
    }
    if (!_validateNoGridInProgress()) {
        return;
    }
    if (!_validatePythonCollectionAllowed()) {
        return;
    }
    if (!_validateAtLeastOneTagSelected()) {
        return;
    }

    StartIqRecording_t startRecording {};
    startRecording.header.command               = COMMAND_ID_START_IQ_RECORDING;
    startRecording.radio_center_frequency_hz    = TagDatabase::instance()->channelizerTuner();
    startRecording.gain                         = _customSettings->gain()->rawValue().toUInt();
    if (startRecording.radio_center_frequency_hz == 0) {
        qgcApp()->showAppMessage(tr("Channelizer tuner failed"));
        return;
    }

    StopIqRecording_t stopRecording {};
    stopRecording.header.command = COMMAND_ID_STOP_IQ_RECORDING;

    const double yawRate = _customSettings->calibrationYawRate()->rawValue().toDouble();

    auto stateMachine = new CustomStateMachine("Calibration Sweep", this);
    stateMachine->setEventMode(CustomStateMachine::CancelOnFlightModeChange);

    Vehicle* vehicle = stateMachine->vehicle();
    // Only an orbit this sweep commanded may be ended by it; any other Orbit belongs to the pilot
    auto orbitSent = std::make_shared<bool>(false);
    auto inOurOrbit = [vehicle = QPointer<Vehicle>(vehicle), orbitSent]() {
        return *orbitSent && vehicle && vehicle->flightMode() == orbitFlightMode();
    };

    // Stationary at the start heading, whatever the vehicle was doing before
    auto holdState              = new SetFlightModeState(stateMachine, holdFlightMode(vehicle));
    auto sendTagsState          = new SendTagsState(stateMachine);
    auto startRecordingState    = new SendTunnelCommandState("StartIqRecording", stateMachine, reinterpret_cast<uint8_t*>(&startRecording), sizeof(startRecording));
    auto announceStartState     = new SayState("AnnounceCalibrationStart", stateMachine, "Recording. Calibration sweep starting");
    // Lets the recorder start and gives the fit a stationary lead-in at the start heading
    auto leadInState            = new DelayState(stateMachine, 10 * 1000);
    auto announceCWState        = new SayState("AnnounceClockwise", stateMachine, "Sweeping clockwise");
    auto clockwiseState         = new YawSweepState(stateMachine, true /* clockwise */, yawRate, 0 /* progressOffsetDeg */);
    auto announceCCWState       = new SayState("AnnounceCounterClockwise", stateMachine, "Sweeping counter clockwise");
    auto counterClockwiseState  = new YawSweepState(stateMachine, false /* clockwise */, yawRate, 360 /* progressOffsetDeg */);
    auto endOrbitHoldState      = new SetFlightModeState(stateMachine, holdFlightMode(vehicle));
    auto stopRecordingState     = new SendTunnelCommandState("StopIqRecording", stateMachine, reinterpret_cast<uint8_t*>(&stopRecording), sizeof(stopRecording));
    auto announceEndState       = new SayState("AnnounceCalibrationEnd", stateMachine, "Calibration sweep complete");
    auto finalState             = new QFinalState(stateMachine);

    holdState->addTransition            (holdState,             &SetFlightModeState::flightModeChanged,     sendTagsState);
    sendTagsState->addTransition        (sendTagsState,         &QState::finished,                          startRecordingState);
    startRecordingState->addTransition  (startRecordingState,   &SendTunnelCommandState::commandSucceeded,  announceStartState);
    announceStartState->addTransition   (announceStartState,    &SayState::advance,                         leadInState);
    leadInState->addTransition          (leadInState,           &DelayState::advance,                       announceCWState);
    announceCWState->addTransition      (announceCWState,       &SayState::advance,                         clockwiseState);
    clockwiseState->addTransition       (clockwiseState,        &YawSweepState::sweepComplete,              announceCCWState);
    announceCCWState->addTransition     (announceCCWState,      &SayState::advance,                         counterClockwiseState);
    // Hold only if still in our orbit. The guarded transition is tried first.
    stateMachine->addGuardedTransition  (counterClockwiseState, &YawSweepState::sweepComplete,              endOrbitHoldState, inOurOrbit);
    counterClockwiseState->addTransition(counterClockwiseState, &YawSweepState::sweepComplete,              stopRecordingState);
    endOrbitHoldState->addTransition    (endOrbitHoldState,     &SetFlightModeState::flightModeChanged,     stopRecordingState);
    stopRecordingState->addTransition   (stopRecordingState,    &SendTunnelCommandState::commandSucceeded,  announceEndState);
    announceEndState->addTransition     (announceEndState,      &SayState::advance,                         finalState);

    connect(clockwiseState,         &YawSweepState::orbitSent, stateMachine, [orbitSent]() { *orbitSent = true; });
    connect(counterClockwiseState,  &YawSweepState::orbitSent, stateMachine, [orbitSent]() { *orbitSent = true; });

    stateMachine->registerStopHandler([this, vehicle = QPointer<Vehicle>(vehicle), inOurOrbit]() {
        if (inOurOrbit()) {
            vehicle->setFlightMode(holdFlightMode(vehicle));
        }
        StopIqRecording_t stop {};
        stop.header.command    = COMMAND_ID_STOP_IQ_RECORDING;
        stop.header.request_id = SendTunnelCommandState::nextRequestId();
        if (!vehicle || !_sendTunnelFrame(vehicle, &stop, sizeof(stop))) {
            qCWarning(CustomPluginLog) << "Not sending STOP_IQ_RECORDING: no compatible controller link";
        }
    });

    stateMachine->setInitialState(holdState);

    // The controller reports nothing during the sweep, so the card is driven locally
    connect(stateMachine, &QStateMachine::finished, this, [this]() {
        DetectorList::instance()->clearDetectors();
        reportCalibrationSweepProgress(OPERATION_STATE_COMPLETE, kCalibrationSweepDegrees, tr("Calibration sweep complete"));
    });
    connect(stateMachine, &QStateMachine::stopped, this, [this]() {
        DetectorList::instance()->clearDetectors();
        reportCalibrationSweepProgress(OPERATION_STATE_FAILED, 0, tr("Calibration sweep cancelled"));
    });

    _startRotationMachine(stateMachine);
}

void CustomPlugin::reportCalibrationSweepProgress(uint32_t state, uint32_t progressDeg, const QString& message)
{
    OperationProgress_t frame {};
    frame.header.command = COMMAND_ID_OPERATION_PROGRESS;
    frame.command        = COMMAND_ID_START_IQ_RECORDING;
    frame.request_id     = 0;
    frame.step           = progressDeg;
    frame.step_count     = kCalibrationSweepDegrees;

    // A request_id 0 operation takes its title from its first frame's message
    const QString title = tr("Calibration sweep");
    const bool cardShowsSweep = _operationProgress.running() && _operationProgress.command() == COMMAND_ID_START_IQ_RECORDING
                                && _operationProgress.title() == title;
    if (!cardShowsSweep) {
        frame.state = OPERATION_STATE_RUNNING;
        TunnelProtocolText::copyClipped(frame.message, title);
        _operationProgress.handleFrame(frame);
    }

    frame.state = state;
    TunnelProtocolText::copyClipped(frame.message, message);

    _operationProgress.handleFrame(frame);
}

void CustomPlugin::_startRotationMachine(CustomStateMachine* stateMachine)
{
    _rotationMachine = stateMachine;
    // Reserve the rotation before start() so a second request during async setup is rejected
    _setRotationInProgress(true);
    connect(stateMachine, &QStateMachine::finished, this, [this]() { _setRotationInProgress(false); });
    connect(stateMachine, &QStateMachine::stopped,  this, [this]() { _setRotationInProgress(false); });
    stateMachine->start();
}

void CustomPlugin::_setRotationInProgress(bool inProgress)
{
    if (_rotationInProgress != inProgress) {
        _rotationInProgress = inProgress;
        emit rotationInProgressChanged(inProgress);
    }
}

void CustomPlugin::startGridPreview(void)
{
    _gridPreview.setDetectionRunning(_controllerStatus == ControllerStatusDetecting);

    Vehicle* vehicle = MultiVehicleManager::instance()->activeVehicle();
    if (const QString error = AutoGridStateMachine::checkVehicle(vehicle); !error.isEmpty()) {
        _gridPreview.clear();
        qgcApp()->showAppMessage(tr("Can't start a grid: %1").arg(error));
        return;
    }

    const AutoGridPreview::Limits limits{
        .widthMin = _customSettings->gridWidth()->rawMin().toDouble(),
        .widthMax = _customSettings->gridWidth()->rawMax().toDouble(),
        .depthMin = _customSettings->gridDepth()->rawMin().toDouble(),
        .depthMax = _customSettings->gridDepth()->rawMax().toDouble(),
        .spacingMin = _customSettings->gridLaneSpacing()->rawMin().toDouble(),
        .spacingMax = _customSettings->gridLaneSpacing()->rawMax().toDouble(),
    };
    // Latched once, at tap: confirm flies exactly this pose (spec §6 step 3)
    _gridPreview.start(AutoGridStateMachine::latchParams(vehicle, _customSettings, unroundedHeadingDeg(vehicle)),
                       limits);
}

void CustomPlugin::startAutoGrid(void)
{
    qCDebug(CustomPluginLog) << "Auto Grid requested";

    // Every refusal ends the preview: the pilot taps Grid again
    auto refuse = [this](const QString& message) {
        qgcApp()->showAppMessage(message);
        _gridPreview.clear();
    };

    Vehicle* vehicle = MultiVehicleManager::instance()->activeVehicle();
    if (const QString error = AutoGridStateMachine::checkVehicle(vehicle); !error.isEmpty()) {
        refuse(error);
        return;
    }
    if (_rotationInProgress) {
        refuse(tr("A rotation is in progress"));
        return;
    }
    if (_gridInProgress) {
        refuse(tr("A grid is already in progress"));
        return;
    }
    // Only the slider opened by the editor's Start grid confirms
    if (!_gridPreview.confirming()) {
        refuse(tr("No grid preview. Tap Grid again."));
        return;
    }
    if (!_gridPreview.valid()) {
        refuse(tr("Grid not started: %1").arg(_gridPreview.error()));
        return;
    }
    if (_gridPreview.movedTooFar(vehicle->coordinate())) {
        refuse(tr("Vehicle moved since the preview. Tap Grid again."));
        return;
    }

    // The previewed plan, never rebuilt after this (spec §9)
    const AutoGridSurvey::Params params = _gridPreview.params();
    const QList<MissionItem*> planItems = _gridPreview.planItems();
    if (planItems.isEmpty()) {
        refuse(tr("Grid not started: the plan is not ready. Tap Grid again."));
        return;
    }
    // The log stays metric, whatever the app's display units
    const AutoGridSurveyBuilder* const builder = _gridPreview.builder();
    const QString logLine =
        AutoGridStateMachine::logLine(params, _gridPreview.laneCount(), planItems.count(), builder->summary()) +
        QStringLiteral(" laneShift %1 extraWidth %2").arg(builder->laneShiftM(), 0, 'f', 3).arg(builder->extraWidthM());
    qCDebug(CustomPluginLog).noquote() << logLine;

    auto stateMachine = new AutoGridStateMachine(params, planItems, this);
    _setGridInProgress(true);
    _gridPreview.setConfirmed();
    connect(stateMachine, &QStateMachine::finished, this, [this]() {
        _setGridInProgress(false);
        _gridPreview.clear();
    });
    connect(stateMachine, &QStateMachine::stopped, this, [this]() {
        _setGridInProgress(false);
        _gridPreview.clear();
    });
    // The Fly View redraws the vehicle's mission on send complete, so the preview hands over to it then
    if (MissionManager* missionManager = vehicle->missionManager()) {
        connect(
            missionManager, &MissionManager::sendComplete, stateMachine,
            [this, stateMachine]() {
                if (stateMachine->inProgress() && !stateMachine->stopping()) {
                    _gridPreview.clear();
                }
            },
            Qt::SingleShotConnection);
    }
    stateMachine->start();
}

void CustomPlugin::_setGridInProgress(bool inProgress)
{
    if (_gridInProgress != inProgress) {
        _gridInProgress = inProgress;
        emit gridInProgressChanged(inProgress);
    }
}

bool CustomPlugin::_validateNoGridInProgress()
{
    if (_gridInProgress) {
        qgcApp()->showAppMessage(tr("A grid is in progress"));
        return false;
    }
    return true;
}

void CustomPlugin::startDetection(void)
{
    if (!_validateVehicleAvailable()) {
        return;
    }
    if (isPythonMode()) {
        qgcApp()->showAppMessage(tr("Start Detection requires the Survey Detection flight mode"));
        return;
    }

    // Survey detection runs until stopped; never leave the controller detecting after landing
    connect(MultiVehicleManager::instance()->activeVehicle(), &Vehicle::armedChanged, this, &CustomPlugin::_stopDetectionOnDisarmed, Qt::UniqueConnection);
    _detectionStartRequested = true;
    _stopDetectionPending = false;
    _stopDetectionRequested = false;
    _startDetectionRunning = true;

    auto stateMachine = new CustomStateMachine("Start Detection", this);
    // An aborted start never reaches Detecting, so nothing is left to stop
    connect(stateMachine, &QStateMachine::stopped, this, [this]() {
        _detectionStartRequested = false;
        _stopDetectionPending = false;
        _startDetectionRunning = false;
    });
    connect(stateMachine, &QStateMachine::finished, this, [this]() { _startDetectionRunning = false; });

    auto startDetectionState = new StartDetectionState(stateMachine);
    auto finalState = new QFinalState(stateMachine);

    // Transitions
    startDetectionState->addTransition(startDetectionState, &CustomState::finished, finalState);

    stateMachine->setInitialState(startDetectionState);

    stateMachine->start();
}

void CustomPlugin::stopDetection(void)
{
    _detectionStartRequested = false;
    _stopDetectionPending = false;
    _stopDetectionRequested = true;

    // Ending the session (user or disarm) invalidates the prior; a cancelled or
    // failed rotation does not, so the retry can still start near the last estimate.
    _priorBearingDeg = qQNaN();

    if (!MultiVehicleManager::instance()->activeVehicle()) {
        // Nothing to send to, but local state must still be torn down
        _sendStopDetectionDirect();
        // The controller was not told, so a Detecting heartbeat may resume logging
        _stopDetectionRequested = false;
        return;
    }

    auto stateMachine = new CustomStateMachine("Stop Detection", this);
    // A failed or cancelled stop leaves the controller detecting, so logging may resume
    connect(stateMachine, &QStateMachine::stopped, this, [this]() { _stopDetectionRequested = false; });

    auto stopDetectionState = new StopDetectionState(stateMachine);
    auto finalState = new QFinalState(stateMachine);

    // Transitions
    stopDetectionState->addTransition(stopDetectionState, &CustomState::finished, finalState);

    stateMachine->setInitialState(stopDetectionState);

    stateMachine->start();
}

void CustomPlugin::rawCapture(void)
{
    auto tagDatabase        = TagDatabase::instance();
    auto tagInfoListModel   = tagDatabase->tagInfoListModel();

    // Find the first selected tag
    TagInfo* selectedTagInfo = nullptr;
    for (int i = 0; i < tagInfoListModel->count(); i++) {
        auto tagInfo = tagInfoListModel->value<TagInfo*>(i);
        if (tagInfo->selected()->rawValue().toUInt()) {
            selectedTagInfo = tagInfo;
            break;
        }
    }
    if (!selectedTagInfo) {
        qCWarning(CustomPluginLog) << "No selected tag found for raw capture";
        return;
    }

    RawCaptureInfo_t rawCapture = {};

    rawCapture.header.command   = COMMAND_ID_RAW_CAPTURE;
    rawCapture.gain             = _customSettings->gain()->rawValue().toUInt();
    rawCapture.frequency_hz     = selectedTagInfo->frequencyMHz()->rawValue().toDouble() * 1000000;

    if (!_validateVehicleAvailable()) {
        return;
    }

    auto stateMachine = new CustomStateMachine("RawCapture", this);

    auto finalState = new QFinalState(stateMachine);

    auto sendTagsState          = new SendTagsState(stateMachine);
    auto sendRawCaptureState    = new SendTunnelCommandState("RawCaptureCommand", stateMachine, (uint8_t*)&rawCapture, sizeof(rawCapture));

    // Send Tags -> Raw Capture
    sendTagsState->addTransition(sendTagsState, &QState::finished, sendRawCaptureState);

    // Raw Capure -> Final State
    sendRawCaptureState->addTransition(sendRawCaptureState, &SendTunnelCommandState::commandSucceeded, finalState);

    stateMachine->setInitialState(sendTagsState);

    stateMachine->start();
}

void CustomPlugin::saveLogs()
{
    SaveLogsInfo_t saveLogsInfo;

    saveLogsInfo.header.command = COMMAND_ID_SAVE_LOGS;

    if (!_validateVehicleAvailable()) {
        return;
    }

    auto stateMachine = new CustomStateMachine("SaveLogs", this);

    auto sendSaveLogsState  = new SendTunnelCommandState("SaveLogsCommand", stateMachine, (uint8_t*)&saveLogsInfo, sizeof(saveLogsInfo));
    auto finalState         = new QFinalState(stateMachine);

    // Send Save Logs -> Final State
    sendSaveLogsState->addTransition(sendSaveLogsState, &SendTunnelCommandState::commandSucceeded, finalState);

    stateMachine->setInitialState(sendSaveLogsState);

    stateMachine->start();
}

void CustomPlugin::cleanLogs()
{
    CleanLogsInfo_t cleanLogsInfo;

    cleanLogsInfo.header.command = COMMAND_ID_CLEAN_LOGS;

    if (!_validateVehicleAvailable()) {
        return;
    }

    auto stateMachine = new CustomStateMachine("CleanLogs", this);

    auto sendCleanLogsState = new SendTunnelCommandState("ClearLogsCommand", stateMachine, (uint8_t*)&cleanLogsInfo, sizeof(cleanLogsInfo));
    auto finalState         = new QFinalState(stateMachine);

    // Send Clean Logs -> Final State
    sendCleanLogsState->addTransition(sendCleanLogsState, &SendTunnelCommandState::commandSucceeded, finalState);

    stateMachine->setInitialState(sendCleanLogsState);

    stateMachine->start();
}

QString CustomPlugin::holdFlightMode(void)
{
    return holdFlightMode(MultiVehicleManager::instance()->activeVehicle());
}

QString CustomPlugin::holdFlightMode(Vehicle* vehicle)
{
    return vehicle->px4Firmware() ? "Hold" : "Guided";
}

QString CustomPlugin::orbitFlightMode()
{
    return QStringLiteral("Orbit");
}

void CustomPlugin::_say(QString text)
{
    qCDebug(CustomPluginLog) << "text:" << text;
    AudioOutput::instance()->say(text.toLower());
}

void CustomPlugin::adjustSettingMetaData(const QString& settingsGroup, FactMetaData& metaData, bool& userVisible)
{
    if (settingsGroup == AppSettings::settingsGroup && metaData.name() == AppSettings::batteryPercentRemainingAnnounceName) {
        metaData.setRawDefaultValue(20);
    } else if (settingsGroup == FlyViewSettings::settingsGroup && metaData.name() == FlyViewSettings::showSimpleCameraControlName) {
        metaData.setRawDefaultValue(false);
    }

    QGCCorePlugin::adjustSettingMetaData(settingsGroup, metaData, userVisible);
}

const QmlObjectListModel* CustomPlugin::customMapItems(void)
{
    return &_customMapItems;
}

void CustomPlugin::_controllerHeartbeatFailed()
{
    _controllerLostHeartbeat = true;
    _operationProgress.reset();
    _setControllerCpuThrottle(0, 0);
    emit controllerLostHeartbeatChanged();
    emit protocolCompatibilityChanged();
}

void CustomPlugin::_setControllerCpuThrottle(uint8_t flags, uint8_t sinceBootFlags)
{
    const bool thermal               = flags & CPU_THROTTLE_FLAG_THERMAL;
    const bool undervoltage          = flags & CPU_THROTTLE_FLAG_UNDERVOLTAGE;
    const bool thermalSinceBoot      = sinceBootFlags & CPU_THROTTLE_FLAG_THERMAL;
    const bool undervoltageSinceBoot = sinceBootFlags & CPU_THROTTLE_FLAG_UNDERVOLTAGE;
    if (thermal == _controllerCpuThermalThrottled && undervoltage == _controllerCpuUndervoltage
        && thermalSinceBoot == _controllerCpuThermalSinceBoot && undervoltageSinceBoot == _controllerCpuUndervoltageSinceBoot) {
        return;
    }

    // No popups; the controller indicator shows the state
    if (thermal && !_controllerCpuThermalThrottled) {
        qCWarning(CustomPluginLog) << "Controller CPU is thermally throttled";
    }
    if (undervoltage && !_controllerCpuUndervoltage) {
        qCWarning(CustomPluginLog) << "Controller CPU reports under-voltage (CPU is throttled)";
    }
    if (thermalSinceBoot && !_controllerCpuThermalSinceBoot) {
        qCWarning(CustomPluginLog) << "Controller CPU has been thermally throttled since boot";
    }
    if (undervoltageSinceBoot && !_controllerCpuUndervoltageSinceBoot) {
        qCWarning(CustomPluginLog) << "Controller CPU has seen under-voltage since boot";
    }

    _controllerCpuThermalThrottled      = thermal;
    _controllerCpuUndervoltage          = undervoltage;
    _controllerCpuThermalSinceBoot      = thermalSinceBoot;
    _controllerCpuUndervoltageSinceBoot = undervoltageSinceBoot;
    emit controllerCpuThrottleChanged();
}

bool CustomPlugin::protocolCompatible() const
{
    return !_controllerLostHeartbeat
        && _controllerProtocolVersion == TUNNEL_PROTOCOL_VERSION;
}

void CustomPlugin::_captureScreen(void)
{
    QString saveFile = QString("%1/Screen-%2.jpg").arg(_csvLogManager.logSavePath(), CSVLogManager::fileTimestamp(QDateTime::currentDateTime()));

    qCDebug(CustomPluginLog) << "saveFile:" << saveFile;

    QScreen *screen = QGuiApplication::primaryScreen();
    QPixmap map = screen->grabWindow(0);
    if (!map.save(saveFile, "JPG")) {
        qCWarning(CustomPluginLog) << "Screen capture save failed saveFile:" << saveFile;
    }
}

void CustomPlugin::captureScreen(void)
{
    // We need to delay the screen capture to allow the dialog to close
    QTimer::singleShot(500, this, [this]() { _captureScreen(); } );
}

void CustomPlugin::clearMap()
{
    _customMapItems.clearAndDeleteContents();
    _minSNR = qQNaN();
    _maxSNR = qQNaN();
    emit minSNRChanged(_minSNR);
    emit maxSNRChanged(_maxSNR);
}

void CustomPlugin::_sendStopDetectionDirect()
{
    _sendCollectionCancel();

    // Local cleanup must happen even when the cancel cannot be transmitted
    _csvLogManager.csvStopFullPulseLog();
    DetectorList::instance()->clearDetectors();
}

void CustomPlugin::_sendCollectionCancel()
{
    if (_activeCollectionId == 0) {
        return;
    }

    FinishCollection_t finishCollection {};
    finishCollection.header.command = COMMAND_ID_FINISH_COLLECTION;
    finishCollection.header.request_id = SendTunnelCommandState::nextRequestId();
    finishCollection.collection_id = _activeCollectionId;
    finishCollection.disposition = COLLECTION_FINISH_CANCEL;

    if (!_sendTunnelFrame(&finishCollection, sizeof(finishCollection))) {
        qCWarning(CustomPluginLog) << "Not sending FINISH_COLLECTION: no compatible controller link";
    }
}

// The controller reverts to its default level on restart, so this is sent on
// every (re)connect as well as when the setting changes. No ACK is awaited: a
// lost frame costs at most one session of the wrong level. SendTagsState also
// re-asserts it (with ACK) at the start of every session, covering a restart
// the heartbeat watchdog could not see.
void CustomPlugin::_sendLogLevel()
{
    SetLogLevel_t setLogLevel {};
    setLogLevel.header.command    = COMMAND_ID_SET_LOG_LEVEL;
    setLogLevel.header.request_id = SendTunnelCommandState::nextRequestId();
    setLogLevel.level             = _customSettings->controllerVerboseLogging()->rawValue().toBool()
                                        ? LOG_LEVEL_VERBOSE : LOG_LEVEL_DEBUG;
    _sendTunnelFrame(&setLogLevel, sizeof(setLogLevel));
}

bool CustomPlugin::_sendTunnelFrame(const void* payload, size_t size)
{
    return _sendTunnelFrame(MultiVehicleManager::instance()->activeVehicle(), payload, size);
}

bool CustomPlugin::_sendTunnelFrame(Vehicle* vehicle, const void* payload, size_t size)
{
    if (size > sizeof(mavlink_tunnel_t::payload)) {
        qCCritical(CustomPluginLog) << "Tunnel frame too large size:" << size
                                    << "max:" << sizeof(mavlink_tunnel_t::payload);
        return false;
    }
    if (!protocolCompatible()) {
        return false;
    }

    if (!vehicle) {
        return false;
    }

    SharedLinkInterfacePtr sharedLink = vehicle->vehicleLinkManager()->primaryLink().lock();
    if (!sharedLink) {
        return false;
    }

    MAVLinkProtocol*        mavlink     = MAVLinkProtocol::instance();
    mavlink_message_t       msg;
    uint8_t                 tunnelPayload[sizeof(mavlink_tunnel_t::payload)] = {};

    memcpy(tunnelPayload, payload, size);

    mavlink_msg_tunnel_pack_chan(
                mavlink->getSystemId(),
                static_cast<uint8_t>(mavlink->getComponentId()),
                sharedLink->mavlinkChannel(),
                &msg,
                vehicle->id(),
                MAV_COMP_ID_ONBOARD_COMPUTER,
                MAV_TUNNEL_PAYLOAD_TYPE_UNKNOWN,
                static_cast<uint8_t>(size),
                tunnelPayload);

    qCDebug(CustomPluginLog).noquote() << TunnelProtocolText::formatMessage(
        TunnelProtocolText::Direction::Sent, tunnelPayload, size);

    vehicle->sendMessageOnLinkThreadSafe(sharedLink.get(), msg);
    return true;
}

void CustomPlugin::_stopDetectionOnDisarmed(bool armed)
{
    if (armed) {
        _stopDetectionPending = false;
        return;
    }
    if (_controllerStatus == ControllerStatusDetecting) {
        stopDetection();
    } else if (_detectionStartRequested) {
        // START_DETECTION not yet reflected in the controller heartbeat; stop when it is
        _stopDetectionPending = true;
    }
}

bool CustomPlugin::_validateAtLeastOneTagSelected()
{
    auto tagDatabase = TagDatabase::instance();
    auto tagInfoListModel = tagDatabase->tagInfoListModel();

    for (int i=0; i<tagInfoListModel->count(); i++) {
        TagInfo* tagInfo = tagInfoListModel->value<TagInfo*>(i);
        if (tagInfo->selected()->rawValue().toUInt()) {
            return true;
        }
    }

    qgcApp()->showAppMessage(tr("At least one tag must be selected"));

    return false;
}

bool CustomPlugin::_validatePythonCollectionAllowed()
{
    if (!isPythonMode()) {
        qgcApp()->showAppMessage(tr("Rotation requires the Auto or Manual Rotation detection flight mode"));
        return false;
    }
    // Controller only accepts START_COLLECTION from HAS_TAGS, not while detection is running
    if (_controllerStatus == ControllerStatusDetecting) {
        qgcApp()->showAppMessage(tr("Stop detection before starting a rotation"));
        return false;
    }
    return true;
}

bool CustomPlugin::_validateVehicleAvailable()
{
    if (!MultiVehicleManager::instance()->activeVehicle()) {
        qgcApp()->showAppMessage(tr("No vehicle connected"));
        return false;
    }
    return true;
}

RotationInfo* CustomPlugin::_currentRotationInfo() const
{
    return _rotationInfoList.count() > 0 ? _rotationInfoList.value<RotationInfo*>(_rotationInfoList.count() - 1) : nullptr;
}

void CustomPlugin::rotationSliceHeading(uint32_t sliceId, double headingDeg)
{
    if (auto* rotationInfo = _currentRotationInfo(); _activeRotation && rotationInfo) {
        rotationInfo->setSliceHeading(sliceId, headingDeg);
    }
}

void CustomPlugin::rotationIsStarting(uint32_t collectionId)
{
    _activeCollectionId = collectionId;
    _lastCollectionStatus = {};
    _lastBearingCollectionId = 0;
    _setActiveRotation(true);

    // Setup up new RotationInfo
    int cSlices = _customSettings->divisions()->rawValue().toInt();
    auto rotationInfo = new RotationInfo(cSlices, this);
    _rotationInfoList.append(rotationInfo);

    CSVLogManager& logManager = csvLogManager();
    logManager.csvStartRotationPulseLog();
    logManager.csvLogRotationStart();

    // Create compass rose ui on map
    QUrl url = QUrl::fromUserInput("qrc:/qml/CustomPulseRoseMapItem.qml");
    PulseRoseMapItem* mapItem = new PulseRoseMapItem(url, _rotationInfoList.count() - 1, MultiVehicleManager::instance()->activeVehicle()->coordinate(), this);
    _customMapItems.append(mapItem);
}

void CustomPlugin::rotationIsEnding()
{
    if (_activeRotation) {
        if (auto* rotationInfo = _currentRotationInfo()) {
            rotationInfo->rotationEnded();
        }
        _setActiveRotation(false);
        _activeCollectionId = 0;
        DetectorList::instance()->stopHeartbeatWatchdogs();

        csvLogManager().csvLogRotationStop();
        csvLogManager().csvStopRotationPulseLog();
    }
}

void CustomPlugin::_handleBearingResult(const mavlink_tunnel_t& tunnel)
{
    if (tunnel.payload_length != sizeof(BearingResult_t)) {
        qCWarning(CustomPluginLog) << "Ignoring BEARING_RESULT payload_length:" << tunnel.payload_length
                                   << "expected:" << sizeof(BearingResult_t);
        return;
    }

    BearingResult_t bearingResult;
    memcpy(&bearingResult, tunnel.payload, sizeof(bearingResult));

    if (!_activeRotation || bearingResult.collection_id != _activeCollectionId) {
        qCWarning(CustomPluginLog) << "Ignoring stale BEARING_RESULT collection_id:" << bearingResult.collection_id
                                   << "active collection_id:" << _activeCollectionId;
        return;
    }

    if (auto* rotationInfo = _currentRotationInfo()) {
        rotationInfo->setBearingResult(bearingResult.bearing_deg, bearingResult.r_squared,
                                       bearingResult.n_valid_slices, bearingResult.best_snr,
                                       bearingResult.confirmed != 0);
    }
    // Any finite estimate beats blind slice order for the next rotation; the
    // controller already folds detection count into r_squared confidence.
    if (std::isfinite(bearingResult.bearing_deg)) {
        _priorBearingDeg = normalizeHeading(bearingResult.bearing_deg);
    }
    _lastBearingCollectionId = bearingResult.collection_id;
    emit bearingResultReceived(bearingResult.collection_id);
}

void CustomPlugin::_handleCollectionStatus(const mavlink_tunnel_t& tunnel)
{
    if (tunnel.payload_length != sizeof(CollectionStatus_t)) {
        qCWarning(CustomPluginLog) << "Ignoring COLLECTION_STATUS payload_length:" << tunnel.payload_length
                                   << "expected:" << sizeof(CollectionStatus_t);
        return;
    }

    CollectionStatus_t status {};
    memcpy(&status, tunnel.payload, sizeof(status));
    // Kept so a listener that connects after the message arrived can replay it
    if (status.collection_id == _activeCollectionId) {
        _lastCollectionStatus = status;
        if (auto* rotationInfo = _currentRotationInfo(); _activeRotation && rotationInfo) {
            rotationInfo->sliceStatus(status.slice_id, status.status);
        }
    }
    emit collectionStatusReceived(
        status.collection_id, status.slice_id, status.status, status.error_code);
}

void CustomPlugin::_setActiveRotation(bool active)
{
    if (_activeRotation != active) {
        _activeRotation = active;
        emit activeRotationChanged(active);
    }
}

double CustomPlugin::unroundedYawDeg(const mavlink_message_t& message)
{
    // VehicleFactGroup::_handleAttitude and _handleAttitudeQuaternion, up to its trunc()
    float yawRadians = 0.0f;
    if (message.msgid == MAVLINK_MSG_ID_ATTITUDE) {
        mavlink_attitude_t attitude{};
        mavlink_msg_attitude_decode(&message, &attitude);
        yawRadians = attitude.yaw;
    } else if (message.msgid == MAVLINK_MSG_ID_ATTITUDE_QUATERNION) {
        mavlink_attitude_quaternion_t attitudeQuaternion{};
        mavlink_msg_attitude_quaternion_decode(&message, &attitudeQuaternion);
        QQuaternion quat(attitudeQuaternion.q1, attitudeQuaternion.q2, attitudeQuaternion.q3, attitudeQuaternion.q4);
        const QQuaternion reprOffset(attitudeQuaternion.repr_offset_q[0], attitudeQuaternion.repr_offset_q[1],
                                     attitudeQuaternion.repr_offset_q[2], attitudeQuaternion.repr_offset_q[3]);
        if (reprOffset.length() >= 0.5f) {
            quat *= reprOffset;
        }
        float roll = 0.0f;
        float pitch = 0.0f;
        float q[] = {quat.scalar(), quat.x(), quat.y(), quat.z()};
        mavlink_quaternion_to_euler(q, &roll, &pitch, &yawRadians);
    } else {
        return qQNaN();
    }
    return normalizeHeading(qRadiansToDegrees(static_cast<double>(QGC::limitAngleToPMPIf(yawRadians))));
}

double CustomPlugin::unroundedHeadingDeg(const Vehicle* vehicle) const
{
    return vehicle ? _unroundedYaw.value(vehicle->id()).deg : qQNaN();
}

void CustomPlugin::_recordUnroundedYaw(Vehicle* vehicle, const mavlink_message_t& message)
{
    // Only the flight controller's attitude, as VehicleFactGroup takes it
    if (!vehicle || (message.sysid != vehicle->id()) || (message.compid != vehicle->compId())) {
        return;
    }
    const bool quaternion = (message.msgid == MAVLINK_MSG_ID_ATTITUDE_QUATERNION);
    if (!quaternion && (message.msgid != MAVLINK_MSG_ID_ATTITUDE)) {
        return;
    }
    UnroundedYaw& yaw = _unroundedYaw[vehicle->id()];
    if (yaw.fromQuaternion && !quaternion) {
        return;
    }
    yaw.deg = unroundedYawDeg(message);
    yaw.fromQuaternion = yaw.fromQuaternion || quaternion;
}

double CustomPlugin::normalizeHeading(double heading)
{
    heading = fmod(heading, 360.0);
    if (heading < 0.0) {
        heading += 360.0;
    }
    // A tiny negative heading rounds up to exactly 360 above
    return (heading >= 360.0) ? 0.0 : heading;
}

const char* CustomPlugin::controllerStatusString(int status)
{
    switch (status) {
    case ControllerStatusIdle:          return "Idle";
    case ControllerStatusReceivingTags: return "ReceivingTags";
    case ControllerStatusHasTags:       return "HasTags";
    case ControllerStatusDetecting:     return "Detecting";
    case ControllerStatusCapture:       return "Capture";
    case ControllerStatusRecording:     return "Recording";
    default:                            return "Unknown";
    }
}
