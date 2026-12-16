#include "app/RuntimeSensorConfigTarget.h"

#include "network/TemperatureTransmissionPolicy.h"
#include "sensors/PressureSensor.h"
#include "sensors/TemperatureSensor.h"
#include "control/TemperatureController.h"

RuntimeSensorConfigTarget::RuntimeSensorConfigTarget(
    PressureSensor& pressureSensor,
    TemperatureTransmissionPolicy& temperatureTransmissionPolicy,
    TemperatureController& temperatureController,
    TemperatureSensor& temperatureSensor
) :
    _pressureSensor(pressureSensor),
    _temperatureTransmissionPolicy(temperatureTransmissionPolicy),
    _temperatureController(temperatureController),
    _temperatureSensor(temperatureSensor)
{
}

void RuntimeSensorConfigTarget::applySensorConfig(const SensorConfig& config)
{
    _pressureSensor.applyConfig(config);
    _temperatureTransmissionPolicy.setSendDeltaC(config.temperatureSendDeltaC);
    _temperatureController.applyConfig(config);
    _temperatureSensor.setMeasurementMaxAgeMs(config.temperatureMeasurementMaxAgeMs);
    applyTemperatureIntervals(config);
}

void RuntimeSensorConfigTarget::applyTemperatureIntervals(const SensorConfig& config)
{
    _temperatureSensor.setMeasurementIntervalMs(config.temperatureSampleIntervalSeconds * 1000U);
    _temperatureTransmissionPolicy.setSupportIntervalMs(config.temperatureSupportIntervalMinutes * 60000U);
}
