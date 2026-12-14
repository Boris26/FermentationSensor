#pragma once

#include <Arduino.h>
#include <DallasTemperature.h>
#include <OneWire.h>

#include "sensors/TemperatureSensorId.h"
#include "sensors/TemperatureSnapshot.h"
#include "storage/TemperatureSensorStore.h"

class TemperatureSensor
{
public:
    TemperatureSensor(
        uint8_t pin,
        TemperatureSensorStore& sensorStore
    );

    void begin();
    bool update(bool onDemandRequested = false);
    bool isOnDemandConversion() const { return _conversionOnDemand; }
    // Session start/resume requires a fresh initial result.
    void requestImmediateMeasurement();
    // Cancel only session-owned initial work, never boot/scan or on-demand work.
    void cancelImmediateMeasurementRequest();
    bool isSessionMeasurementReady() const;
    void acknowledgeSessionMeasurement();

    void refresh();
    bool requestDiscovery();
    bool resetSensorAssignments();
    bool isConversionInProgress() const;
    bool areAllSensorsConnected();

    float getBeerTemperature() const;
    float getAmbientTemperature() const;

    const TemperatureSensorId& getAmbientSensorId() const { return _ambientSensorId; }
    const TemperatureSensorId& getBeerSensorId() const { return _beerSensorId; }
    bool hasMeasurementAttempted() const { return _measurementAttempted; }
    bool isLastMeasurementValid() const
    {
        return _measurementAttempted && _lastMeasurementValid;
    }
    bool isAmbientLastMeasurementValid() const { return _ambientMeasurementValid; }
    bool isBeerLastMeasurementValid() const { return _beerMeasurementValid; }
    unsigned long getBeerMeasurementMs() const { return _beerMeasurementMs; }

    int getDetectedDeviceCount() const;
    bool getDetectedAddress(int index, DeviceAddress& address) const;
    bool isAmbientSensorConnected() const;
    bool isBeerSensorConnected() const;
    unsigned long getLastBusScanMs() const { return _lastBusScanMs; }

    bool hasAmbientDiagnosticUpdate() const { return _ambientDiagnosticUpdatePending; }
    bool hasBeerDiagnosticUpdate() const { return _beerDiagnosticUpdatePending; }
    bool isAmbientDiagnosticFailed() const { return _ambientDiagnosticFailed; }
    bool isBeerDiagnosticFailed() const { return _beerDiagnosticFailed; }
    const char* getAmbientDiagnosticError() const { return _ambientDiagnosticError; }
    const char* getBeerDiagnosticError() const { return _beerDiagnosticError; }
    void acknowledgeAmbientDiagnosticUpdate() { _ambientDiagnosticUpdatePending = false; }
    void acknowledgeBeerDiagnosticUpdate() { _beerDiagnosticUpdatePending = false; }

    const TemperatureMeasurement& completedMeasurement() const { return _completed; }
    const TemperatureSensorSnapshot& getAmbientSnapshot() const { return _health[0]; }
    const TemperatureSensorSnapshot& getBeerSnapshot() const { return _health[1]; }
    bool isDiscoveryInProgress() const { return _discovering; }
    const char* getDiscoveryError() const { return _discoveryError; }

private:
    void loadAssignments();
    void startDiscovery();
    void discoveryStep();
    void finishDiscovery();
    void startRole();
    void checkRoleBusy(uint32_t now);
    void finishRole();
    void recordRole(const char* error, float value = DEVICE_DISCONNECTED_C);
    bool finishCycle();
    void updateDiagnostic(uint8_t role, const char* error);

    OneWire _oneWire;
    static constexpr uint8_t MAX_DISCOVERED = 8;
    TemperatureSensorId _discovered[MAX_DISCOVERED];
    TemperatureSensorId _discoveryWork[MAX_DISCOVERED];
    uint8_t _discoveredCount = 0;
    uint8_t _discoveryCount = 0;
    uint8_t _searchAttempts = 0;
    bool _discovering = false;
    const char* _discoveryError = nullptr;
    bool _assignmentsReadable = false;
    TemperatureSensorSnapshot _health[2];
    TemperatureReading _readings[2];
    TemperatureReading _cycleReadings[2];
    TemperatureMeasurement _completed;
    uint8_t _role = 0;
    enum class RolePhase : uint8_t { Idle, WaitingForBusy, WaitingForCompletion, HoldingBus };
    RolePhase _rolePhase = RolePhase::Idle;
    uint8_t _busyChecks = 0;
    uint32_t _lastBusyCheckMs = 0;

    TemperatureSensorStore& _sensorStore;

    TemperatureSensorId _ambientSensorId;
    TemperatureSensorId _beerSensorId;

    float _ambientTemperature =
        DEVICE_DISCONNECTED_C;

    float _beerTemperature =
        DEVICE_DISCONNECTED_C;
    unsigned long _beerMeasurementMs = 0;

    bool _measurementAttempted = false;
    bool _lastMeasurementValid = false;
    bool _conversionInProgress = false;
    bool _conversionOnDemand = false;
    bool _discardConversion = false;
    bool _immediateMeasurementRequested = false;
    // Logical session work is independent of the physical bus conversion.
    enum class SessionMeasurementState : uint8_t {
        NONE, START_PENDING, WAITING_RESULT, READY
    };
    SessionMeasurementState _sessionMeasurementState = SessionMeasurementState::NONE;
    bool _conversionSessionMeasurement = false;

    uint32_t _lastMeasurementMs = 0;
    uint32_t _conversionStartedMs = 0;
    unsigned long _lastBusScanMs = 0;

    bool _ambientMeasurementValid = false;
    bool _beerMeasurementValid = false;

    bool _ambientDiagnosticUpdatePending = false;
    bool _beerDiagnosticUpdatePending = false;
    bool _ambientDiagnosticInitialized = false;
    bool _beerDiagnosticInitialized = false;
    bool _ambientDiagnosticFailed = false;
    bool _beerDiagnosticFailed = false;
    const char* _ambientDiagnosticError = nullptr;
    const char* _beerDiagnosticError = nullptr;
};
