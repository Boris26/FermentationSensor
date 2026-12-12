#include <Arduino.h>
#include "control/SerialHeatingActuator.h"

void SerialHeatingActuator::begin()
{
    _initialized = false;
    setHeating(false);
}

void SerialHeatingActuator::setHeating(bool enabled)
{
    if (_initialized && _heating == enabled) return;
    _initialized = true;
    _heating = enabled;
    Serial.print("[Heating][SHADOW] ");
    Serial.println(enabled ? "Heizung EIN" : "Heizung AUS");
}
