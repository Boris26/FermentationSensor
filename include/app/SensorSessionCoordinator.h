#pragma once

#include <Arduino.h>
#include "session/MeasurementSession.h"
#include "sensors/TemperatureSnapshot.h"

class MeasurementButton;
class MeasurementTransport;
class PressureSensor;
class StatusController;
class ServerClient;
class RemoteLogger;
class TemperatureSensor;
class TemperatureTransmissionPolicy;
class TemperatureController;

class SensorSessionCoordinator
{
public:
    SensorSessionCoordinator(
        TemperatureSensor& temperatureSensor,
        PressureSensor& pressureSensor,
        MeasurementButton& button,
        MeasurementSession& session,
        TemperatureTransmissionPolicy& temperaturePolicy,
        MeasurementTransport& transport,
        StatusController& status,
        ServerClient& serverClient,
        RemoteLogger& remoteLogger,
        TemperatureController& temperatureController
    );

    void begin();
    void updateInput();
    void updateMeasurements(bool sequenceReady);
    void updateSessionInput();
    bool sensorsReady() const { return _sensorsReady; }

private:
    void updateSensorInitialization();
    void initializeSessionIfSensorsReady();
    void queueTemperatureIfEligible(bool sequenceReady, bool newMeasurement,
        const TemperatureMeasurement& measurement);
    void handleStopMeasurementRequests();
    void handleMeasurementAssignments();
    void applyMeasurementAssignment(const String& beerId);
    void handleRegistrationEstablished();
    void handleTemperatureRequest(bool sequenceReady);
    bool publishMeasurementState(MeasurementState state, bool force = false);
    void resetSessionRuntime(bool clearAssignment);
    void publishTemperatureDiagnostics();

    TemperatureSensor& _temperatureSensor;
    PressureSensor& _pressureSensor;
    MeasurementButton& _button;
    MeasurementSession& _session;
    TemperatureTransmissionPolicy& _temperaturePolicy;
    MeasurementTransport& _transport;
    StatusController& _status;
    ServerClient& _serverClient;
    RemoteLogger& _remoteLogger;
    TemperatureController& _temperatureController;
    MeasurementState _lastState = MeasurementState::IDLE;
    MeasurementState _lastPublishedState = MeasurementState::IDLE;
    bool _hasPublishedState = false;
    bool _sensorsReady = false;
    bool _sensorReadinessInitialized = false;
    bool _sessionInitialized = false;
    bool _initialMeasurementPending = false;
    String _temperatureRequestId;
    bool _requestConversionStarted = false;
    uint32_t _temperatureRequestedAtMs = 0;
    uint32_t _lastSensorCheckMs = 0;
    uint32_t _lastSensorRecoveryScanMs = 0;
    bool _hasSensorRecoveryScan = false;
};
