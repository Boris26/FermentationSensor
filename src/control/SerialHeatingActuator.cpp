#include "network/Log.h"
#include "control/SerialHeatingActuator.h"

void SerialHeatingActuator::begin()
{
    setHeating(false);
}

void SerialHeatingActuator::setHeating(bool enabled)
{
    if (_initialized && _heating == enabled) return;
    const bool initial = !_initialized;
    _initialized = true;
    _heating = enabled;
    LOG(INFO, "HeatingActuator", "[SHADOW] Heating %s physical_heating=false initial=%s",
        enabled ? "ON" : "OFF", initial ? "true" : "false");
}
