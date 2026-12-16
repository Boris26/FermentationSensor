#pragma once

#include "config/SensorConfigService.h"

class PressureSensor;
class TemperatureTransmissionPolicy;
class TemperatureController;
class TemperatureSensor;

class RuntimeSensorConfigTarget : public SensorConfigTarget
{
public:
    RuntimeSensorConfigTarget(
        PressureSensor& pressureSensor,
        TemperatureTransmissionPolicy& temperatureTransmissionPolicy,
        TemperatureController& temperatureController,
        TemperatureSensor& temperatureSensor
    );

    void applyTemperatureIntervals(const SensorConfig& config) override;
    void applySensorConfig(const SensorConfig& config) override;

private:
    PressureSensor& _pressureSensor;
    TemperatureTransmissionPolicy& _temperatureTransmissionPolicy;
    TemperatureController& _temperatureController;
    TemperatureSensor& _temperatureSensor;
};
