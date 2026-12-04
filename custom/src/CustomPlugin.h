#pragma once

#include "QGCCorePlugin.h"
#include "QmlObjectListModel.h"
#include "CustomOptions.h"
#include "CustomSettings.h"
#include "TunnelProtocol.h"
#include "DetectorList.h"
#include "TagDatabase.h"
#include "CSVLogManager.h"
#include "CompanionLogDownloader.h"
#include "OperationProgress.h"
#include "AutoGridPreview.h"

#include <QElapsedTimer>
#include <QGeoCoordinate>
#include <QHash>
#include <QPointer>
#include <QTimer>
#include <QFile>
#include <QtQml/QQmlAbstractUrlInterceptor>
#include <cmath>

class CustomState;
class CustomStateMachine;
class RotationInfo;
class QState;
class QQmlApplicationEngine;

using namespace TunnelProtocol;

class CustomPlugin : public QGCCorePlugin
{
    Q_OBJECT

public:
    CustomPlugin(QObject* parent = nullptr);
    ~CustomPlugin();

    static QGCCorePlugin *instance();

    // IMPORTANT: This enum must match the heartbeat status values in TunnelProtocol.h
    enum ControllerStatus {
        ControllerStatusIdle           = HEARTBEAT_STATUS_IDLE,
        ControllerStatusReceivingTags  = HEARTBEAT_STATUS_RECEIVING_TAGS,
        ControllerStatusHasTags        = HEARTBEAT_STATUS_HAS_TAGS,
        ControllerStatusDetecting      = HEARTBEAT_STATUS_DETECTING,
        ControllerStatusCapture        = HEARTBEAT_STATUS_CAPTURE,
        ControllerStatusRecording      = HEARTBEAT_STATUS_RECORDING
    };
    Q_ENUM(ControllerStatus)

    Q_PROPERTY(bool                 controllerLostHeartbeat MEMBER  _controllerLostHeartbeat    NOTIFY controllerLostHeartbeatChanged)
    Q_PROPERTY(int                  controllerStatus        MEMBER  _controllerStatus           NOTIFY controllerStatusChanged)
    Q_PROPERTY(bool                 controllerCpuThermalThrottled MEMBER _controllerCpuThermalThrottled NOTIFY controllerCpuThrottleChanged)
    Q_PROPERTY(bool                 controllerCpuUndervoltage MEMBER _controllerCpuUndervoltage NOTIFY controllerCpuThrottleChanged)
    Q_PROPERTY(bool                 controllerCpuThermalSinceBoot MEMBER _controllerCpuThermalSinceBoot NOTIFY controllerCpuThrottleChanged)
    Q_PROPERTY(bool                 controllerCpuUndervoltageSinceBoot MEMBER _controllerCpuUndervoltageSinceBoot NOTIFY controllerCpuThrottleChanged)
    Q_PROPERTY(uint                 controllerProtocolVersion READ controllerProtocolVersion    NOTIFY protocolCompatibilityChanged)
    Q_PROPERTY(bool                 protocolCompatible      READ protocolCompatible             NOTIFY protocolCompatibilityChanged)
    Q_PROPERTY(QmlObjectListModel*  detectorList            READ    detectorList                CONSTANT)
    Q_PROPERTY(TagDatabase*         tagDatabase             READ    tagDatabase                 CONSTANT)
    Q_PROPERTY(CompanionLogDownloader* companionLogDownloader READ companionLogDownloader       CONSTANT)
    Q_PROPERTY(OperationProgress*   operationProgress       READ    operationProgress           CONSTANT)
    Q_PROPERTY(AutoGridPreview*     gridPreview             READ    gridPreview                 CONSTANT)
    Q_PROPERTY(double               maxSNR                  MEMBER  _maxSNR                     NOTIFY maxSNRChanged)
    Q_PROPERTY(double               minSNR                  MEMBER  _minSNR                     NOTIFY minSNRChanged)
    Q_PROPERTY(bool                 activeRotation          MEMBER  _activeRotation             NOTIFY activeRotationChanged)
    Q_PROPERTY(bool                 rotationInProgress      READ    rotationInProgress          NOTIFY rotationInProgressChanged)
    Q_PROPERTY(bool                 gridInProgress          READ    gridInProgress              NOTIFY gridInProgressChanged)
    Q_PROPERTY(QmlObjectListModel*  rotationInfoList        READ    rotationInfoList          CONSTANT)

    CustomSettings*     customSettings  () { return _customSettings; }
    bool                isPythonMode    () { return _customSettings->isPythonMode(); }
    DetectorList *      detectorList() { return DetectorList::instance(); }
    QString             holdFlightMode();
    static QString      holdFlightMode(Vehicle* vehicle);
    static QString      orbitFlightMode();  // PX4 only
    uint32_t            controllerProtocolVersion() const { return _controllerProtocolVersion; }
    bool                protocolCompatible() const;
    bool                hasPriorBearing() const { return std::isfinite(_priorBearingDeg); }
    double              priorBearingDeg() const { return _priorBearingDeg; }
    // True from the moment a rotation state machine starts until it finishes or is stopped
    bool                rotationInProgress() const { return _rotationInProgress; }
    // True from the moment an Auto Grid machine starts until it finishes or is stopped
    bool                gridInProgress() const { return _gridInProgress; }
    const CollectionStatus_t& lastCollectionStatus() const { return _lastCollectionStatus; }
    // Collection whose BEARING_RESULT has arrived (0 = none yet for the active collection)
    uint32_t            lastBearingCollectionId() const { return _lastBearingCollectionId; }

    CSVLogManager&          csvLogManager() { return _csvLogManager; }
    void                    rotationIsStarting(uint32_t collectionId = 0);
    void                    rotationSliceHeading(uint32_t sliceId, double headingDeg);
    void                    rotationIsEnding();
    QmlObjectListModel*     rotationInfoList() { return &_rotationInfoList; }

    TagDatabase* tagDatabase();
    CompanionLogDownloader* companionLogDownloader() { return &_companionLogDownloader; }
    OperationProgress*      operationProgress() { return &_operationProgress; }
    AutoGridPreview*        gridPreview() { return &_gridPreview; }
    /// Shows calibration sweep progress (degrees turned across both turns, 0..kCalibrationSweepDegrees) on the progress card.
    void                    reportCalibrationSweepProgress(uint32_t state, uint32_t progressDeg, const QString& message);
    static constexpr uint32_t kCalibrationSweepDegrees = 720;

    Q_INVOKABLE void autoDetection      ();
    Q_INVOKABLE void startRotation      (void);
    /// Cancels a running rotation without RTL and holds the vehicle where it is.
    Q_INVOKABLE void pauseRotation      (void);
    Q_INVOKABLE void calibrationSweep   (void);
    Q_INVOKABLE void startDetection     (void);
    Q_INVOKABLE void stopDetection      (void);
    Q_INVOKABLE void rawCapture         (void);
    Q_INVOKABLE void captureScreen      (void);
    Q_INVOKABLE void saveLogs           (void);
    Q_INVOKABLE void cleanLogs          (void);
    Q_INVOKABLE void clearMap           (void);
    /// Grid tapped: latches the pose and the settings into gridPreview and opens its editor
    Q_INVOKABLE void startGridPreview   (void);
    /// Grid confirmed: flies the previewed grid, or refuses with an app message
    Q_INVOKABLE void startAutoGrid      (void);

    // Overrides from QGCCorePlugin
    void                init                    (void) final;
    void                linkConfigurationsLoaded(LinkManager* linkManager) final;
    void                registerCustomSettings  (SettingsManager* settingsManager) final;
    bool                mavlinkMessage          (Vehicle *vehicle, LinkInterface *link, const mavlink_message_t &message) final;
    QGCOptions*         options                 (void) final { return qobject_cast<QGCOptions*>(_customOptions); }
    void                adjustSettingMetaData   (const QString& settingsGroup, FactMetaData& metaData, bool& userVisible) final;
    const QmlObjectListModel* customMapItems    (void) final;
    const QVariantList& toolBarIndicators       (void) final;

    QQmlApplicationEngine* createQmlApplicationEngine  (QObject* parent) final;
    void                   destroyQmlApplicationEngine (QQmlApplicationEngine* qmlEngine) final;

    static double normalizeHeading(double heading);
    static const char* controllerStatusString(int status);

    /// Yaw in degrees, [0, 360), from an ATTITUDE or ATTITUDE_QUATERNION message, worked out as
    /// VehicleFactGroup does but not truncated to whole degrees. NaN for any other message.
    static double unroundedYawDeg(const mavlink_message_t& message);

    /// The vehicle's latest unrounded yaw (unroundedYawDeg) from its flight controller. QGC's heading() Fact is the
    /// same value truncated, for display. Once ATTITUDE_QUATERNION has arrived ATTITUDE is ignored, as in
    /// VehicleFactGroup. NaN until one has arrived.
    double unroundedHeadingDeg(const Vehicle* vehicle) const;

signals:
    void controllerLostHeartbeatChanged ();
    void controllerStatusChanged        ();
    void controllerCpuThrottleChanged   ();
    void protocolCompatibilityChanged   ();
    void maxSNRChanged                  (double maxSNR);
    void minSNRChanged                  (double minSNR);
    void activeRotationChanged          (bool activeRotation);
    void rotationInProgressChanged      (bool rotationInProgress);
    void gridInProgressChanged          (bool gridInProgress);
    void pythonDetectorResultReceived   (uint32_t tagId);  // confirmed, low-confidence, or no-pulse
    void collectionStatusReceived       (uint32_t collectionId, uint32_t sliceId, uint32_t status, uint32_t errorCode);
    void bearingResultReceived          (uint32_t collectionId);

private slots:
    void _controllerHeartbeatFailed(void);
    void _setControllerCpuThrottle(uint8_t flags, uint8_t sinceBootFlags);
    void _stopDetectionOnDisarmed(bool armed);
    void _vehicleAdded(void);
    bool _validateAtLeastOneTagSelected();
    bool _validatePythonCollectionAllowed();
    bool _validateVehicleAvailable();

private:
    void    _addDefaultUdpLink          (LinkManager* linkManager, const QString& name, quint16 localPort, const QString& hostName, quint16 hostPort);
    void _recordUnroundedYaw(Vehicle* vehicle, const mavlink_message_t& message);
    void    _handleUavrtPulse           (Vehicle* vehicle, const mavlink_tunnel_t& tunnel);
    void    _handlePythonPulse          (const mavlink_tunnel_t& tunnel);
    void    _handleDetectorHeartbeat    (const mavlink_tunnel_t& tunnel);
    void    _handleTunnelHeartbeat      (const LinkInterface* link, const mavlink_tunnel_t& tunnel);
    void    _handleBearingResult        (const mavlink_tunnel_t& tunnel);
    void    _handleCollectionStatus     (const mavlink_tunnel_t& tunnel);
    void    _handleOperationProgress    (const mavlink_tunnel_t& tunnel);
    void    _updateSNRRange             (double snr);
    void    _say                        (QString text);
    bool    _useSNRForPulseStrength     (void) { return _customSettings->useSNRForPulseStrength()->rawValue().toBool(); }
    void    _captureScreen              (void);
    void    _setActiveRotation          (bool active);
    /// Latest rotation's info, or nullptr before the first rotation.
    RotationInfo* _currentRotationInfo  (void) const;
    void    _startRotationMachine       (CustomStateMachine* stateMachine);
    void    _setRotationInProgress      (bool inProgress);
    void    _setGridInProgress          (bool inProgress);
    /// Shows an app message and returns false while an Auto Grid runs
    bool    _validateNoGridInProgress   (void);
    void    _sendStopDetectionDirect    (void);
    void    _sendCollectionCancel       (void);
    void    _sendLogLevel               (void);
    /// Fire-and-forget tunnel frame outside a state machine; false if no compatible link.
    bool    _sendTunnelFrame            (const void* payload, size_t size);
    bool    _sendTunnelFrame            (Vehicle* vehicle, const void* payload, size_t size);
    void    _pairTelemetryForFolder     (const QString& folderPath);
    void    _resumePulseLogIfNeeded     (void);

    bool                    _activeRotation     = false;
    bool                    _rotationInProgress = false;
    QPointer<CustomStateMachine> _rotationMachine;
    bool                    _gridInProgress     = false;
    uint32_t                _activeCollectionId = 0;
    CollectionStatus_t      _lastCollectionStatus {};
    uint32_t                _lastBearingCollectionId = 0;
    int                     _controllerStatus   = ControllerStatusIdle;
    bool                    _controllerCpuThermalThrottled = false;
    bool                    _controllerCpuUndervoltage = false;
    bool                    _controllerCpuThermalSinceBoot = false;
    bool                    _controllerCpuUndervoltageSinceBoot = false;
    uint32_t                _controllerProtocolVersion = 0;
    bool                    _protocolMismatchReported = false;
    bool                    _uavrtWrongModeReported = false;
    bool                    _pythonWrongModeReported = false;
    bool                    _detectionStartRequested = false;   // survey start requested, heartbeat not yet Detecting
    bool                    _stopDetectionPending = false;      // disarmed during that window; stop once controller reports Detecting
    bool                    _startDetectionRunning = false;     // Start Detection state machine still running
    bool                    _stopDetectionRequested = false;    // stop sent, heartbeat not yet out of Detecting
    bool                    _pulseLogResumeFailed = false;      // resume failed; retry on next status change

    QmlObjectListModel      _rotationInfoList;

    CustomOptions*          _customOptions;
    CustomSettings*         _customSettings;
    int                     _vehicleFrequency;
    int                     _lastPulseSendIndex;
    int                     _missedPulseCount;
    QmlObjectListModel      _customMapItems;
    QVariantList            _toolbarIndicators;

    bool                    _controllerLostHeartbeat = true;
    QTimer                  _controllerHeartbeatTimer;
    QElapsedTimer           _orphanRecordingStopTimer;
    static constexpr int    kOrphanRecordingStopIntervalMSecs = 5000;

    CSVLogManager           _csvLogManager;
    CompanionLogDownloader  _companionLogDownloader;
    OperationProgress       _operationProgress;
    AutoGridPreview         _gridPreview;

    double                  _maxSNR = qQNaN();
    double                  _minSNR = qQNaN();
    double                  _priorBearingDeg = qQNaN();

    struct UnroundedYaw
    {
        double deg = qQNaN();
        bool fromQuaternion = false;
    };

    QHash<int, UnroundedYaw> _unroundedYaw;  ///< By vehicle id

    QQmlApplicationEngine*  _qmlEngine = nullptr;
    class CustomOverrideInterceptor* _urlInterceptor = nullptr;
};

/// Redirects qrc:/qml/<path> to :/Custom/qml/<path> when the custom build ships an override.
class CustomOverrideInterceptor : public QQmlAbstractUrlInterceptor
{
public:
    QUrl intercept(const QUrl& url, QQmlAbstractUrlInterceptor::DataType type) final;
};
