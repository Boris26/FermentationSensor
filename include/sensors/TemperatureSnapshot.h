#pragma once

#include <stdint.h>

// Completed values are independent of discovery and recovery. Timestamps use
// the ESP32's 32-bit millisecond clock; validity must never be inferred from a
// timestamp being nonzero (a valid sample can occur at clock rollover).
struct TemperatureReading {
    TemperatureReading() = default;
    TemperatureReading(float value, bool valid, uint32_t atMs, const char* error)
        : celsius(value), valid(valid), atMs(atMs), error(error) {}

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

enum class SensorConnectionState : uint8_t { UNKNOWN, NOT_CONFIGURED, CONNECTED, DISCONNECTED };
enum class TemperatureMeasurementState : uint8_t {
    UNKNOWN, VALID, CONVERSION_ERROR, READ_ERROR, CRC_ERROR, INVALID_VALUE, STALE
};

// Error pointers refer to static strings. lastValid remains available for
// diagnosis after a failure, while currentTemperature() exposes only live data.
struct TemperatureSensorSnapshot {
    bool configured = false;
    SensorConnectionState connection = SensorConnectionState::UNKNOWN;
    TemperatureMeasurementState measurement = TemperatureMeasurementState::UNKNOWN;
    TemperatureReading lastValid;
    const char* assignmentError = nullptr;
    const char* lastError = nullptr;
    bool hasAttempted = false;
    uint32_t lastAttemptMs = 0;
    uint32_t consecutiveFailures = 0;
    const char* historicalLastError = nullptr;
    uint32_t lastFailureMs = 0;
    uint32_t totalFailures = 0;

    bool hasReachabilityCheck = false;
    uint32_t lastReachabilityCheckMs = 0;
    bool hasConfirmedReachability = false;
    bool reachabilityConfirmed = false;
    uint32_t lastConfirmedReachabilityMs = 0;
    uint32_t consecutiveReachabilityFailures = 0;
    uint32_t totalReachabilityFailures = 0;

    bool hasCurrentMeasurement() const { return measurement == TemperatureMeasurementState::VALID; }
    float currentTemperature() const { return hasCurrentMeasurement() ? lastValid.celsius : TemperatureReading{}.celsius; }
    bool hasCurrentReachabilityConfirmation() const
    {
        return connection == SensorConnectionState::CONNECTED && reachabilityConfirmed;
    }
};
