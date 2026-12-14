#pragma once

#include <stdint.h>

// Completed values are independent of discovery and recovery. Timestamps use
// the ESP32's 32-bit millisecond clock; validity must never be inferred from a
// timestamp being nonzero (a valid sample can occur at clock rollover).
struct TemperatureReading {
    float celsius = -127.0f;
    bool valid = false;
    uint32_t atMs = 0;
    const char* error = nullptr;
};

struct TemperatureMeasurement {
    uint32_t sequence = 0;
    bool onDemand = false;
    bool session = false;
    TemperatureReading ambient;
    TemperatureReading beer;
};

// Passive health information. Error pointers refer only to static string
// literals. An invalid configured ROM is represented by assignmentError and
// must not silently become an unassigned role eligible for automatic learning.
struct TemperatureSensorSnapshot {
    bool configured = false;
    // Last discovery or CRC-valid addressed read; independent of conversion errors.
    bool present = false;
    const char* assignmentError = nullptr;
    const char* lastError = nullptr;
    uint32_t lastAttemptMs = 0;
    uint32_t lastSuccessMs = 0;
    uint32_t consecutiveFailures = 0;
    // Bounded history survives successful recovery; lastError is active only.
    const char* historicalLastError = nullptr;
    uint32_t lastFailureMs = 0;
    uint32_t totalFailures = 0;
};
