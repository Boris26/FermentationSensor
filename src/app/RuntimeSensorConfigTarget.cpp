#include "app/RuntimeSensorConfigTarget.h"

#include "network/TemperatureTransmissionPolicy.h"
#include "sensors/PressureSensor.h"
#include "control/TemperatureController.h"

RuntimeSensorConfigTarget::RuntimeSensorConfigTarget(
    PressureSensor& pressureSensor,
    TemperatureTransmissionPolicy& temperatureTransmissionPolicy,
    TemperatureController& temperatureController
) :
    _pressureSensor(pressureSensor),
    _temperatureTransmissionPolicy(temperatureTransmissionPolicy),
    _temperatureController(temperatureController)
{
}

void RuntimeSensorConfigTarget::applySensorConfig(const SensorConfig& config)
{
    _pressureSensor.applyConfig(config);
    _temperatureTransmissionPolicy.setSendDeltaC(config.temperatureSendDeltaC);
    _temperatureController.applyConfig(config);
}
