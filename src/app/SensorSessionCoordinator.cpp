#include <Arduino.h>

#include "app/SensorSessionCoordinator.h"
#include "app/MeasurementTransport.h"
#include "app/StatusController.h"
#include "config/Config.h"
#include "input/MeasurementButton.h"
#include "network/TemperatureTransmissionPolicy.h"
#include "network/ServerClient.h"
#include "network/RemoteLogger.h"
#include "control/TemperatureController.h"
#include "sensors/PressureSensor.h"
#include "sensors/TemperatureSensor.h"

namespace
{
constexpr unsigned long TEMPERATURE_REQUEST_LIFETIME_MS = 5000;

String temperatureSensorIdString(const TemperatureSensorId& id)
{
    if (!id.isValid()) return "";
    static constexpr char HEX_DIGITS[] = "0123456789ABCDEF";
    String value;
    value.reserve(23);
    for (size_t i = 0; i < TemperatureSensorId::SIZE; ++i) {
        if (i > 0) value += ':';
        value += HEX_DIGITS[(id.bytes[i] >> 4) & 0x0F];
        value += HEX_DIGITS[id.bytes[i] & 0x0F];
    }
    return value;
}
}

SensorSessionCoordinator::SensorSessionCoordinator(
    TemperatureSensor& temperatureSensor, PressureSensor& pressureSensor,
    MeasurementButton& button, MeasurementSession& session,
    TemperatureTransmissionPolicy& temperaturePolicy,
    MeasurementTransport& transport, StatusController& status,
    ServerClient& serverClient, RemoteLogger& remoteLogger,
    TemperatureController& temperatureController
) : _temperatureSensor(temperatureSensor), _pressureSensor(pressureSensor),
    _button(button), _session(session), _temperaturePolicy(temperaturePolicy),
    _transport(transport), _status(status), _serverClient(serverClient),
    _remoteLogger(remoteLogger), _temperatureController(temperatureController)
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
    const bool ready = _temperatureSensor.areAllSensorsConnected();
    if (!_sensorReadinessInitialized || ready != _sensorsReady) {
        Serial.println(ready ? "Temperature sensors ready." : "Temperature sensors not ready.");
        _sensorReadinessInitialized = true;
    }
    _sensorsReady = ready;
    if (!ready) return;
    if (!_sessionInitialized) {
        _session.begin();
        _sessionInitialized = true;
        _lastState = _session.getState();
        _status.showMeasurementState(_lastState);
        Serial.println("Measurement session initialized.");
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
    if (!forceInitialMeasurement && !_temperaturePolicy.shouldSend(
            measurement.beer.celsius,
            measurement.ambient.celsius
        )) return;

    const float beer = measurement.beer.celsius;
    const float ambient = measurement.ambient.celsius;
    const bool equivalentReconnectSnapshot = !forceInitialMeasurement &&
        _temperaturePolicy.isCurrentMeasurementRequested() &&
        _transport.lastTemperatureIsEquivalent(beer, ambient);
    if (equivalentReconnectSnapshot || _transport.bufferTemperature(
        beer, ambient, static_cast<uint32_t>(millis())
    )) {
        _temperaturePolicy.recordQueuedMeasurement(beer, ambient);
        if (forceInitialMeasurement) _temperatureSensor.acknowledgeSessionMeasurement();
        _initialMeasurementPending = false;
    }
}

void SensorSessionCoordinator::updateMeasurements(bool sequenceReady)
{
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
    publishTemperatureDiagnostics();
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
                completed.ambient.celsius, ambientValid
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
        const bool connected = _serverClient.isConnected() && _serverClient.isRegistered();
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
    if (!_serverClient.takeTemperatureRequest(requestId)) return;
    if (!sequenceReady) {
        _serverClient.sendTemperatureRequestError(requestId, "MEASUREMENT_UNAVAILABLE");
    } else if (!_temperatureRequestId.isEmpty()) {
        _serverClient.sendTemperatureRequestError(requestId, "SENSOR_BUSY");
    } else {
        _temperatureRequestId = requestId;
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
        Serial.print("Measurement runtime state resynchronized after registration: ");
        switch (current) {
            case MeasurementState::IDLE: Serial.println("IDLE"); break;
            case MeasurementState::RUNNING: Serial.println("RUNNING"); break;
            case MeasurementState::PAUSED: Serial.println("PAUSED"); break;
        }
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
    Serial.print("Measurement runtime state sent: ");
    switch (state) {
        case MeasurementState::IDLE: Serial.println("IDLE"); break;
        case MeasurementState::RUNNING: Serial.println("RUNNING"); break;
        case MeasurementState::PAUSED: Serial.println("PAUSED"); break;
    }
    return true;
}

void SensorSessionCoordinator::handleStopMeasurementRequests()
{
    while (_serverClient.takeStopMeasurementRequest()) {
        resetSessionRuntime(true);
        _serverClient.sendStopMeasurementAck();
        Serial.println("Measurement session stopped.");
    }
}

void SensorSessionCoordinator::handleMeasurementAssignments()
{
    String beerId;
    bool acknowledgementRequired = false;
    while (_serverClient.takeMeasurementAssignment(beerId, acknowledgementRequired)) {
        applyMeasurementAssignment(beerId);
        if (acknowledgementRequired) _serverClient.sendAssignMeasurementAck(beerId);
        Serial.println("Measurement assignment accepted.");
    }
}

void SensorSessionCoordinator::applyMeasurementAssignment(const String& beerId)
{
    if (_serverClient.finishedBeerId() == beerId) return;
    Serial.print("MEASUREMENT_ASSIGNMENT_CHANGED from=");
    Serial.print(_serverClient.finishedBeerId());
    Serial.print(" to="); Serial.println(beerId);
    // One existing reset path for both ASSIGN and registration reconciliation.
    resetSessionRuntime(true);
    if (!beerId.isEmpty()) _serverClient.assignFinishedBeerContext(beerId);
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

void SensorSessionCoordinator::publishTemperatureDiagnostics()
{
    if (_temperatureSensor.hasAmbientDiagnosticUpdate()) {
        const String sensorId = temperatureSensorIdString(_temperatureSensor.getAmbientSensorId());
        if (_temperatureSensor.isAmbientDiagnosticFailed()) {
            String message = "TEMPERATURE_SENSOR_FAILED role=AMBIENT sensorId=";
            message += sensorId;
            if (_temperatureSensor.getAmbientDiagnosticError() != nullptr) {
                message += " error=";
                message += _temperatureSensor.getAmbientDiagnosticError();
            }
            _remoteLogger.error("TemperatureSensor", message.c_str());
        } else {
            String message = "TEMPERATURE_SENSOR_RECOVERED role=AMBIENT sensorId=";
            message += sensorId;
            _remoteLogger.info("TemperatureSensor", message.c_str());
        }
        _temperatureSensor.acknowledgeAmbientDiagnosticUpdate();
    }

    if (_temperatureSensor.hasBeerDiagnosticUpdate()) {
        const String sensorId = temperatureSensorIdString(_temperatureSensor.getBeerSensorId());
        if (_temperatureSensor.isBeerDiagnosticFailed()) {
            String message = "TEMPERATURE_SENSOR_FAILED role=BEER sensorId=";
            message += sensorId;
            if (_temperatureSensor.getBeerDiagnosticError() != nullptr) {
                message += " error=";
                message += _temperatureSensor.getBeerDiagnosticError();
            }
            _remoteLogger.error("TemperatureSensor", message.c_str());
        } else {
            String message = "TEMPERATURE_SENSOR_RECOVERED role=BEER sensorId=";
            message += sensorId;
            _remoteLogger.info("TemperatureSensor", message.c_str());
        }
        _temperatureSensor.acknowledgeBeerDiagnosticUpdate();
    }
}
