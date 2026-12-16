#pragma once

#include <stddef.h>
#include <stdint.h>
#include "config/LogLevel.h"

struct SensorConfig {
    static constexpr uint16_t VERSION = 4;
    static constexpr bool DEFAULT_EVENT_DIAGNOSTICS = true;
    static constexpr bool DEFAULT_RAW_PRESSURE_DIAGNOSTICS = false;
    static constexpr bool DEFAULT_REMOTE_LOGGING_ENABLED = true;
    static constexpr LogLevel DEFAULT_LOG_LEVEL = LogLevel::INFO;
    static constexpr size_t REMOTE_LOGGING_URL_LENGTH = 192;
    static constexpr char DEFAULT_REMOTE_LOGGING_URL[] = "http://192.168.178.72:9428/insert/jsonline";
    static constexpr uint32_t DEFAULT_SAMPLE_INTERVAL_MS = 100;
    static constexpr uint32_t DEFAULT_CALIBRATION_MS = 300000;
    static constexpr float DEFAULT_MIN_TRIGGER_DELTA_PA = 0.50f;
    static constexpr float DEFAULT_NOISE_FACTOR = 5.0f;
    static constexpr float DEFAULT_RELEASE_FACTOR = 0.40f;
    static constexpr uint32_t DEFAULT_MIN_DURATION_MS = 100;
    static constexpr uint32_t DEFAULT_MAX_DURATION_MS = 1000;
    static constexpr uint32_t DEFAULT_REFRACTORY_MS = 500;
    static constexpr float DEFAULT_BASELINE_TRACKING_ALPHA = 0.001f;
    static constexpr uint32_t DEFAULT_ACTIVITY_WINDOW_MS = 60000;
    static constexpr float DEFAULT_TEMPERATURE_SEND_DELTA_C = 1.0f;
    static constexpr uint32_t DEFAULT_TEMPERATURE_SAMPLE_INTERVAL_SECONDS = 30;
    static constexpr uint32_t MAX_TEMPERATURE_SAMPLE_INTERVAL_SECONDS = 3600;
    static constexpr uint32_t DEFAULT_TEMPERATURE_SUPPORT_INTERVAL_MINUTES = 300;
    static constexpr uint32_t MAX_TEMPERATURE_SUPPORT_INTERVAL_MINUTES = 10080;
    static constexpr float DEFAULT_TEMPERATURE_HYSTERESIS_C = 0.50f;
    static constexpr uint32_t DEFAULT_MINIMUM_HEATING_ON_TIME_SECONDS = 30;
    static constexpr uint32_t DEFAULT_MINIMUM_HEATING_OFF_TIME_SECONDS = 30;
    static constexpr uint32_t DEFAULT_TEMPERATURE_MEASUREMENT_MAX_AGE_MS = 180000;
    static constexpr uint32_t DEFAULT_TEMPERATURE_CONTROL_STATE_MAX_AGE_MS = 60000;
    bool eventDiagnosticsEnabled;
    bool rawPressureDiagnosticsEnabled;
    uint32_t sampleIntervalMs;
    uint32_t calibrationMs;
    float minTriggerDeltaPa;
    float noiseFactor;
    float releaseFactor;
    uint32_t minDurationMs;
    uint32_t maxDurationMs;
    uint32_t refractoryMs;
    float baselineTrackingAlpha;
    uint32_t bubbleActivityWindowMs;
    float temperatureSendDeltaC;
    bool remoteLoggingEnabled;
    LogLevel logLevel;
    char remoteLoggingUrl[REMOTE_LOGGING_URL_LENGTH];
    float temperatureHysteresisC;
    uint32_t minimumHeatingOnTimeSeconds;
    uint32_t minimumHeatingOffTimeSeconds;
    uint32_t temperatureMeasurementMaxAgeMs;
    uint32_t temperatureControlStateMaxAgeMs;
    uint32_t temperatureSampleIntervalSeconds;
    uint32_t temperatureSupportIntervalMinutes;

    static SensorConfig defaults();
    bool validate(const char*& error) const;
    bool operator==(const SensorConfig& other) const;
    bool operator!=(const SensorConfig& other) const { return !(*this == other); }
};
