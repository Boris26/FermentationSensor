#pragma once

#include <Arduino.h>
#include <DallasTemperature.h>
#include <OneWire.h>

#include "sensors/TemperatureSensorId.h"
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

private:
    unsigned long getConversionTimeMs();

    void printSensorAddress(
        const DeviceAddress& address
    );

    TemperatureSensorId toSensorId(
        const DeviceAddress& address
    ) const;

    bool isAmbientSensor(
        const DeviceAddress& address
    ) const;

    bool isBeerSensor(
        const DeviceAddress& address
    ) const;

    bool isSensorConnected(
        const TemperatureSensorId& sensorId
    ) const;

    void updateTemperatureDiagnostic(
        bool configured,
        bool found,
        bool valid,
        bool& initialized,
        bool& failed,
        const char*& error,
        bool& updatePending
    );

    uint8_t _pin;

    OneWire _oneWire;
    mutable DallasTemperature _sensors;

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

    unsigned long _lastMeasurementMs = 0;
    unsigned long _conversionStartedMs = 0;
    unsigned long _conversionTimeMs = 0;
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
