#include "CustomStateMachine.h"
#include "CustomLoggingCategory.h"
#include "CustomPlugin.h"

#include "QGCApplication.h"
#include "AudioOutput.h"
#include "MultiVehicleManager.h"
#include "Vehicle.h"

CustomStateMachine::CustomStateMachine(const QString& machineName, QObject* parent)
    : QGCStateMachine(machineName, MultiVehicleManager::instance()->activeVehicle(), parent)
{
    connect(this, &CustomStateMachine::stopped, this, [this]() {
        qobject_cast<CustomPlugin*>(CustomPlugin::instance())->rotationIsEnding();
        if (!_vehicleLost) {
            disconnect(vehicle(), &Vehicle::flightModeChanged, this, &CustomStateMachine::_flightModeChanged);
        }
    });

    // finished() is not followed by stopped(), so a machine that completes normally must also drop the watch
    connect(this, &CustomStateMachine::finished, this, [this]() {
        if (!_vehicleLost) {
            disconnect(vehicle(), &Vehicle::flightModeChanged, this, &CustomStateMachine::_flightModeChanged);
        }
    });

    // Callers guard against a null active vehicle before constructing a machine
    connect(vehicle(), &Vehicle::flightModeChanged, this, &CustomStateMachine::_flightModeChanged);
    connect(MultiVehicleManager::instance(), &MultiVehicleManager::vehicleRemoved, this, &CustomStateMachine::_vehicleRemoved);
}

void CustomStateMachine::setError(const QString& errorString)
{
    // stop() is asynchronous: a state timer can still fire after a pilot cancel and must not RTL
    if (_stopping) {
        qCDebug(CustomPluginLog) << "machine:" << objectName() << "ignoring error while stopping:" << errorString;
        return;
    }
    _stopping = true;

    const bool rtlOnError = _eventMode & RTLOnError;

    qCWarning(CustomPluginLog) << "machine:" << objectName() << "error:" << errorString;
    _errorString = errorString;
    if (!_vehicleLost && vehicle()->airborne()) {
        AudioOutput::instance()->say(QStringLiteral("%1 failed. %2").arg(objectName()).arg(rtlOnError ? "Returning" : "User is in control of vehicle"));
        if (rtlOnError) {
            vehicle()->setFlightMode(vehicle()->rtlFlightMode());
        }
    } else {
        AudioOutput::instance()->say(QStringLiteral("%1 failed").arg(objectName()));
    }
    displayError();
    _runStopHandler();
    _stopAndDelete();
}

void CustomStateMachine::displayError()
{
    qCWarning(CustomPluginLog) << "error:" << _errorString;
    qgcApp()->showAppMessage(_errorString);
    _errorString.clear();
}

void CustomStateMachine::cancel()
{
    if (_stopping || !inProgress()) {
        return;
    }
    _cancelForUser();
}

void CustomStateMachine::_cancelForUser()
{
    _stopping = true;
    disconnect(vehicle(), &Vehicle::flightModeChanged, this, &CustomStateMachine::_flightModeChanged);
    AudioOutput::instance()->say(QStringLiteral("%1 cancelled. User is in control of vehicle.").arg(objectName()));
    _runStopHandler();
    _stopAndDelete();
}

void CustomStateMachine::_flightModeChanged(const QString& flightMode)
{
    if (_flightModeChangeHandler && (_eventMode & CancelOnFlightModeChange)) {
        _flightModeChangeHandler(flightMode);
        return;
    }

    const QString holdFlightMode = CustomPlugin::holdFlightMode(vehicle());

    if (_eventMode & CancelOnFlightModeChange && flightMode != holdFlightMode
        && (_allowedFlightMode.isEmpty() || flightMode != _allowedFlightMode)) {
        _cancelForUser();
    }
}

void CustomStateMachine::_vehicleRemoved(Vehicle* vehicle)
{
    if (vehicle != this->vehicle() || _vehicleLost) {
        return;
    }
    _vehicleLost = true;
    disconnect(vehicle, &Vehicle::flightModeChanged, this, &CustomStateMachine::_flightModeChanged);

    if (!inProgress()) {
        return;
    }
    qCWarning(CustomPluginLog) << "Vehicle removed while running, cancelling machine:" << objectName();
    _stopping = true;
    AudioOutput::instance()->say(QStringLiteral("%1 cancelled. Vehicle disconnected.").arg(objectName()));
    _runStopHandler();
    _stopAndDelete();
}

void CustomStateMachine::setEventMode(uint eventMode)
{
    if (eventMode == 0) {
        qCDebug(CustomPluginLog) << "Clearing all event modes";
    } else {
        if (eventMode & CancelOnFlightModeChange) {
            qCDebug(CustomPluginLog) << "Setting event mode: CancelOnFlightModeChange";
        }
        if (eventMode & RTLOnError) {
            qCDebug(CustomPluginLog) << "Setting event mode: RTLOnError";
        }
    }
    _eventMode = eventMode;
}

void CustomStateMachine::_stopAndDelete()
{
    connect(this, &QStateMachine::stopped, this, &QObject::deleteLater);
    stop();
}

void CustomStateMachine::_runStopHandler()
{
    if (_stopHandler) {
        auto handler = std::exchange(_stopHandler, nullptr);
        handler();
    }
}
