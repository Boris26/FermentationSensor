#include "network/Log.h"
#include "control/SerialHeatingActuator.h"

void SerialHeatingActuator::begin()
{
    _initialized = false;
    setHeating(false);
}

void SerialHeatingActuator::setHeating(bool enabled)
{
    if (_initialized && _heating == enabled) return;
    const bool initial = !_initialized;
    _initialized = true;
    _heating = enabled;
    LOG(INFO, "HeatingActuator", "Heating %s mode=SHADOW physical_heating=false initial=%s",
        enabled ? "ON" : "OFF", initial ? "true" : "false");
}
