#pragma once

#include <stdint.h>

struct TemperatureControlState {
    float targetTemperatureC = 0.0f;
    bool targetTemperatureValid = false;
    bool controlEnabled = false;
    uint32_t sequence = 0;
    unsigned long receivedAtMs = 0;
    // Local socket identity; never serialized onto the gateway protocol.
    uint32_t connectionGeneration = 0;
};
