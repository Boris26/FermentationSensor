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
    void requestImmediateMeasurement();
    void cancelImmediateMeasurementRequest();

    void refresh();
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

private:
    unsigned long getConversionTimeMs();

    void printSensorAddress(
        const DeviceAddress& address
    );

    TemperatureSensorId toSensorId(
        const DeviceAddress& address
    );

    bool isAmbientSensor(
        const DeviceAddress& address
    );

    bool isBeerSensor(
        const DeviceAddress& address
    );

    bool isSensorConnected(
        const TemperatureSensorId& sensorId
    );

    uint8_t _pin;

    OneWire _oneWire;
    DallasTemperature _sensors;

    TemperatureSensorStore& _sensorStore;

    TemperatureSensorId _ambientSensorId;
    TemperatureSensorId _beerSensorId;

    float _ambientTemperature =
        DEVICE_DISCONNECTED_C;

    float _beerTemperature =
        DEVICE_DISCONNECTED_C;

    bool _measurementAttempted = false;
    bool _lastMeasurementValid = false;
    bool _conversionInProgress = false;
    bool _conversionOnDemand = false;
    bool _discardConversion = false;
    bool _immediateMeasurementRequested = false;

    unsigned long _lastMeasurementMs = 0;
    unsigned long _conversionStartedMs = 0;
    unsigned long _conversionTimeMs = 0;
};
