#include <Arduino.h>

#include "app/SensorSessionCoordinator.h"
#include "app/MeasurementTransport.h"
#include "app/StatusController.h"
#include "config/Config.h"
#include "input/MeasurementButton.h"
#include "network/TemperatureTransmissionPolicy.h"
#include "network/ServerClient.h"
#include "network/Log.h"
#include "control/TemperatureController.h"
#include "sensors/PressureSensor.h"
#include "sensors/TemperatureSensor.h"

namespace
{
constexpr unsigned long TEMPERATURE_REQUEST_LIFETIME_MS = 5000;
}

SensorSessionCoordinator::SensorSessionCoordinator(
    TemperatureSensor& temperatureSensor, PressureSensor& pressureSensor,
    MeasurementButton& button, MeasurementSession& session,
    TemperatureTransmissionPolicy& temperaturePolicy,
    MeasurementTransport& transport, StatusController& status,
    ServerClient& serverClient,
    TemperatureController& temperatureController
) : _temperatureSensor(temperatureSensor), _pressureSensor(pressureSensor),
    _button(button), _session(session), _temperaturePolicy(temperaturePolicy),
    _transport(transport), _status(status), _serverClient(serverClient),
    _temperatureController(temperatureController)
{
}

void SensorSessionCoordinator::begin()
{
    _pressureSensor.begin();
    _temperatureSensor.begin();
    _button.begin();
}

void SensorSessionCoordinator::initializeSessionIfSensorsReady()
{
    _sensorsReady = _temperatureSensor.isAmbientLastMeasurementValid() &&
        _temperatureSensor.isBeerLastMeasurementValid();
    if (!_sensorsReady) return;
    if (!_sessionInitialized) {
        _session.begin();
        _sessionInitialized = true;
        _lastState = _session.getState();
        _status.showMeasurementState(_lastState);
        LOG(DEBUG, "MeasurementSession", "Measurement session initialized.");
    }
}

void SensorSessionCoordinator::updateSensorInitialization()
{
    if (_temperatureSensor.isConversionInProgress()) return;

    const uint32_t now = static_cast<uint32_t>(millis());
    if (static_cast<uint32_t>(now - _lastSensorCheckMs) < SENSOR_CHECK_INTERVAL_MS) return;
    _lastSensorCheckMs = now;

    // Readiness and status are passive snapshots. A recovery request queues
    // bounded bus work owned exclusively by TemperatureSensor.
    initializeSessionIfSensorsReady();
    if (_sensorsReady) return;

    // A failed role must not create a tight retry loop or erase the other
    // role's completed measurement while recovery is scheduled.
    if (
        _hasSensorRecoveryScan &&
        static_cast<uint32_t>(now - _lastSensorRecoveryScanMs) < SENSOR_RECOVERY_SCAN_INTERVAL_MS
    ) {
        return;
    }

    _lastSensorRecoveryScanMs = now;
    _hasSensorRecoveryScan = true;
    _temperatureSensor.refresh();
    initializeSessionIfSensorsReady();
}

void SensorSessionCoordinator::queueTemperatureIfEligible(
    bool sequenceReady, bool newMeasurement, const TemperatureMeasurement& measurement
)
{
    if (!sequenceReady || !newMeasurement || !_sessionInitialized ||
        !_sensorsReady || !_session.isRunning()) return;

    const bool forceInitialMeasurement = _initialMeasurementPending;
    if (forceInitialMeasurement && !_temperatureSensor.isSessionMeasurementReady()) return;
    const uint32_t nowMs = millis();
    if (!forceInitialMeasurement && !_temperaturePolicy.shouldSend(
            measurement.beer.celsius, measurement.ambient.celsius, nowMs
        )) return;

    const float beer = measurement.beer.celsius;
    const float ambient = measurement.ambient.celsius;
    const bool equivalentReconnectSnapshot = !forceInitialMeasurement &&
        _temperaturePolicy.isCurrentMeasurementRequested() &&
        !_temperaturePolicy.isSupportValueDue(nowMs) &&
        _transport.lastTemperatureIsEquivalent(beer, ambient);
    if (equivalentReconnectSnapshot) {
        _temperaturePolicy.clearCurrentMeasurementRequest();
        return;
    }
    if (_transport.bufferTemperature(beer, ambient, nowMs, forceInitialMeasurement)) {
        _temperaturePolicy.recordQueuedMeasurement(beer, ambient, static_cast<uint32_t>(millis()));
        if (forceInitialMeasurement) _temperatureSensor.acknowledgeSessionMeasurement();
        _initialMeasurementPending = false;
    }
}

void SensorSessionCoordinator::updateMeasurements(bool sequenceReady)
{
    _pressureSensor.updateAvailability();
    handleStopMeasurementRequests();
    // Reconcile before capturing or replying with any measurements on the new
    // socket, including registrations carrying a changed/removed assignment.
    handleMeasurementAssignments();
    handleTemperatureRequest(sequenceReady);
    const bool wasConverting = _temperatureSensor.isConversionInProgress();
    const uint32_t previousSequence = _temperatureSensor.completedMeasurement().sequence;
    const bool newMeasurement = _temperatureSensor.update(
        !_temperatureRequestId.isEmpty() && !_requestConversionStarted
    );
    // Snapshot the completed result before discovery/recovery can update health.
    // The sequence also identifies completed partial and failed measurements.
    const TemperatureMeasurement completed = _temperatureSensor.completedMeasurement();
    const bool newResult = completed.sequence != previousSequence;
    const bool converting = _temperatureSensor.isConversionInProgress();
    if (!wasConverting && converting && _temperatureSensor.isOnDemandConversion()) {
        _requestConversionStarted = true;
    }
    if (newResult) initializeSessionIfSensorsReady();
    if (newResult && !completed.onDemand) {
        queueTemperatureIfEligible(sequenceReady, newMeasurement, completed);
    }
    // A start may fail synchronously. Conversely, an old on-demand conversion
    // may finish after its request expired: never attach that result to a new ID.
    const bool ownsResult = _requestConversionStarted || !wasConverting;
    if (newResult && completed.onDemand && ownsResult && !_temperatureRequestId.isEmpty()) {
        const bool beerValid = completed.beer.valid;
        const bool ambientValid = completed.ambient.valid;
        if (beerValid || ambientValid) {
            _transport.sendRequestedTemperature(
                _temperatureRequestId,
                completed.beer.celsius, beerValid,
                completed.ambient.celsius, ambientValid,
                _temperatureRequestAssignmentId.c_str(), !_session.isRunning()
            );
        } else {
            _serverClient.sendTemperatureRequestError(_temperatureRequestId, "TEMPERATURE_READ_FAILED");
        }
        _temperatureRequestId = "";
        _requestConversionStarted = false;
    }
    // Recovery may change live health, but cannot change the response above.
    updateSensorInitialization();
}

void SensorSessionCoordinator::handleTemperatureRequest(bool sequenceReady)
{
    if (!_temperatureRequestId.isEmpty()) {
        const bool connected = _serverClient.isConnected() && _serverClient.isRegistered() &&
            _serverClient.connectionGeneration() == _temperatureRequestGeneration;
        const bool expired = static_cast<uint32_t>(static_cast<uint32_t>(millis()) -
            _temperatureRequestedAtMs) >= TEMPERATURE_REQUEST_LIFETIME_MS;
        if (!connected || expired) {
            if (connected) {
                _serverClient.sendTemperatureRequestError(
                    _temperatureRequestId, "MEASUREMENT_UNAVAILABLE"
                );
            }
            _temperatureRequestId = "";
            _requestConversionStarted = false;
        }
    }
    String requestId;
    String assignmentId;
    if (!_serverClient.takeTemperatureRequest(requestId, &assignmentId)) return;
    if (!sequenceReady) {
        _serverClient.sendTemperatureRequestError(requestId, "MEASUREMENT_UNAVAILABLE");
    } else if (!_temperatureRequestId.isEmpty()) {
        _serverClient.sendTemperatureRequestError(requestId, "SENSOR_BUSY");
    } else {
        _temperatureRequestId = requestId;
        _temperatureRequestAssignmentId = assignmentId;
        _temperatureRequestGeneration = _serverClient.connectionGeneration();
        _temperatureRequestedAtMs = static_cast<uint32_t>(millis());
    }
}

void SensorSessionCoordinator::updateInput()
{
    _button.update();
}

void SensorSessionCoordinator::updateSessionInput()
{
    handleStopMeasurementRequests();
    handleMeasurementAssignments();
    handleRegistrationEstablished();
    if (_sessionInitialized && _button.wasPressed()) {
        _session.handleButtonPress();
        const MeasurementState current = _session.getState();
        if (current == MeasurementState::RUNNING) {
            _pressureSensor.onSessionRunning();
            _temperatureSensor.requestImmediateMeasurement();
            _initialMeasurementPending = true;
        }
        else if (current == MeasurementState::PAUSED) _pressureSensor.onSessionPaused();
        if (current != _lastState) {
            _status.showMeasurementState(current);
            publishMeasurementState(current);
            _lastState = current;
        }
    }
    if (_sessionInitialized && _session.isRunning()) _pressureSensor.update();
}

void SensorSessionCoordinator::handleRegistrationEstablished()
{
    if (!_serverClient.takeRegistrationEstablished()) return;

    const MeasurementState current = _session.getState();
    if (publishMeasurementState(current, true)) {
        _serverClient.sendTemperatureRequestSupport();
    }
}

bool SensorSessionCoordinator::publishMeasurementState(
    MeasurementState state, bool force
)
{
    if (!force && _hasPublishedState && state == _lastPublishedState) return false;
    if (!_serverClient.sendMeasurementState(state)) return false;

    _lastPublishedState = state;
    _hasPublishedState = true;
    LOG(DEBUG, "MeasurementSession", "Measurement runtime state sent: %s",
        state == MeasurementState::IDLE ? "IDLE" : state == MeasurementState::RUNNING ? "RUNNING" : "PAUSED");
    return true;
}

void SensorSessionCoordinator::handleStopMeasurementRequests()
{
    while (_serverClient.takeStopMeasurementRequest()) {
        const bool changed = _session.getState() != MeasurementState::IDLE || !_serverClient.finishedBeerId().isEmpty();
        resetSessionRuntime(true);
        _serverClient.sendStopMeasurementAck();
        if (changed) LOG(INFO, "MeasurementSession", "Measurement session stopped.");
    }
}

void SensorSessionCoordinator::handleMeasurementAssignments()
{
    String beerId;
    String assignmentId;
    bool acknowledgementRequired = false;
    while (_serverClient.takeMeasurementAssignment(beerId, acknowledgementRequired, &assignmentId)) {
        applyMeasurementAssignment(beerId, assignmentId);
        if (acknowledgementRequired) _serverClient.sendAssignMeasurementAck(beerId, assignmentId);
    }
}

void SensorSessionCoordinator::applyMeasurementAssignment(const String& beerId, const String& assignmentId)
{
    if (_serverClient.finishedBeerId() == beerId && _serverClient.assignmentId() == assignmentId) return;
    LOG(INFO, "MeasurementSession", "MEASUREMENT_ASSIGNMENT_CHANGED from=%s revision=%s to=%s revision=%s",
        _serverClient.finishedBeerId().c_str(), _serverClient.assignmentId().c_str(),
        beerId.c_str(), assignmentId.c_str());
    // One existing reset path for both ASSIGN and registration reconciliation.
    resetSessionRuntime(true);
    if (!beerId.isEmpty()) _serverClient.assignFinishedBeerContext(beerId, assignmentId);
}

void SensorSessionCoordinator::resetSessionRuntime(bool clearAssignment)
{
    const MeasurementState previousState = _session.getState();
    _session.stop();
    _temperatureSensor.cancelImmediateMeasurementRequest();
    _transport.resetRuntimeState();
    _temperaturePolicy.resetRuntimeState();
    _pressureSensor.onSessionStopped();
    _temperatureController.clearControlState();
    _initialMeasurementPending = false;
    if (clearAssignment) _serverClient.clearFinishedBeerContext();
    _lastState = MeasurementState::IDLE;
    _status.showMeasurementState(MeasurementState::IDLE);
    if (previousState != MeasurementState::IDLE) {
        publishMeasurementState(MeasurementState::IDLE);
    }
}
