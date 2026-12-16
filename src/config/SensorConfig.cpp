#include "config/SensorConfig.h"

#include <cmath>
#include <cstring>

constexpr char SensorConfig::DEFAULT_REMOTE_LOGGING_URL[];

SensorConfig SensorConfig::defaults()
{
    SensorConfig c = {};
    c.eventDiagnosticsEnabled = DEFAULT_EVENT_DIAGNOSTICS;
    c.rawPressureDiagnosticsEnabled = DEFAULT_RAW_PRESSURE_DIAGNOSTICS;
    c.sampleIntervalMs = DEFAULT_SAMPLE_INTERVAL_MS;
    c.calibrationMs = DEFAULT_CALIBRATION_MS;
    c.minTriggerDeltaPa = DEFAULT_MIN_TRIGGER_DELTA_PA;
    c.noiseFactor = DEFAULT_NOISE_FACTOR;
    c.releaseFactor = DEFAULT_RELEASE_FACTOR;
    c.minDurationMs = DEFAULT_MIN_DURATION_MS;
    c.maxDurationMs = DEFAULT_MAX_DURATION_MS;
    c.refractoryMs = DEFAULT_REFRACTORY_MS;
    c.baselineTrackingAlpha = DEFAULT_BASELINE_TRACKING_ALPHA;
    c.bubbleActivityWindowMs = DEFAULT_ACTIVITY_WINDOW_MS;
    c.temperatureSendDeltaC = DEFAULT_TEMPERATURE_SEND_DELTA_C;
    c.remoteLoggingEnabled = DEFAULT_REMOTE_LOGGING_ENABLED;
    c.logLevel = DEFAULT_LOG_LEVEL;
    strncpy(c.remoteLoggingUrl, DEFAULT_REMOTE_LOGGING_URL, sizeof(c.remoteLoggingUrl) - 1);
    c.remoteLoggingUrl[sizeof(c.remoteLoggingUrl) - 1] = '\0';
    c.temperatureHysteresisC = DEFAULT_TEMPERATURE_HYSTERESIS_C;
    c.minimumHeatingOnTimeSeconds = DEFAULT_MINIMUM_HEATING_ON_TIME_SECONDS;
    c.minimumHeatingOffTimeSeconds = DEFAULT_MINIMUM_HEATING_OFF_TIME_SECONDS;
    c.temperatureMeasurementMaxAgeMs = DEFAULT_TEMPERATURE_MEASUREMENT_MAX_AGE_MS;
    c.temperatureControlStateMaxAgeMs = DEFAULT_TEMPERATURE_CONTROL_STATE_MAX_AGE_MS;
    c.temperatureSampleIntervalSeconds = DEFAULT_TEMPERATURE_SAMPLE_INTERVAL_SECONDS;
    c.temperatureSupportIntervalMinutes = DEFAULT_TEMPERATURE_SUPPORT_INTERVAL_MINUTES;
    return c;
}

bool SensorConfig::validate(const char*& error) const
{
#define REQUIRE(condition, message) do { if (!(condition)) { error = message; return false; } } while (0)
    REQUIRE(sampleIntervalMs > 0 && sampleIntervalMs <= 60000, "sampleIntervalMs must be 1..60000");
    REQUIRE(calibrationMs > 0 && calibrationMs <= 3600000, "calibrationMs must be 1..3600000");
    REQUIRE(std::isfinite(minTriggerDeltaPa) && minTriggerDeltaPa > 0 && minTriggerDeltaPa <= 10000, "minTriggerDeltaPa must be finite and 0..10000");
    REQUIRE(std::isfinite(noiseFactor) && noiseFactor > 0 && noiseFactor <= 100, "noiseFactor must be finite and 0..100");
    REQUIRE(std::isfinite(releaseFactor) && releaseFactor > 0 && releaseFactor < 1, "releaseFactor must be finite and between 0 and 1");
    REQUIRE(minDurationMs > 0 && minDurationMs <= 60000, "minDurationMs must be 1..60000");
    REQUIRE(maxDurationMs >= minDurationMs && maxDurationMs <= 300000, "maxDurationMs must be >= minDurationMs and <= 300000");
    REQUIRE(refractoryMs <= 60000, "refractoryMs must be 0..60000");
    REQUIRE(std::isfinite(baselineTrackingAlpha) && baselineTrackingAlpha > 0 && baselineTrackingAlpha < 1, "baselineTrackingAlpha must be finite and between 0 and 1");
    REQUIRE(bubbleActivityWindowMs >= 1000 && bubbleActivityWindowMs <= 3600000 && bubbleActivityWindowMs % 1000 == 0, "windowMs must be whole seconds from 1000..3600000");
    REQUIRE(std::isfinite(temperatureSendDeltaC) && temperatureSendDeltaC > 0 && temperatureSendDeltaC <= 50, "sendDeltaC must be finite and 0..50");
    REQUIRE(logLevel <= LogLevel::ERROR, "invalid log level");
    REQUIRE(remoteLoggingUrl[0] != '\0', "remoteLoggingUrl must not be empty");
    REQUIRE(std::strncmp(remoteLoggingUrl, "http://", 7) == 0, "remoteLoggingUrl must use http://");
    REQUIRE(std::memchr(remoteLoggingUrl, '\0', REMOTE_LOGGING_URL_LENGTH) != nullptr, "remoteLoggingUrl is too long");
    REQUIRE(std::isfinite(temperatureHysteresisC) && temperatureHysteresisC >= 0.1f && temperatureHysteresisC <= 5.0f, "temperatureHysteresisC must be finite and 0.1..5.0");
    REQUIRE(minimumHeatingOnTimeSeconds <= 86400, "minimumHeatingOnTimeSeconds must be 0..86400");
    REQUIRE(minimumHeatingOffTimeSeconds <= 86400, "minimumHeatingOffTimeSeconds must be 0..86400");
    REQUIRE(temperatureMeasurementMaxAgeMs >= 1000 && temperatureMeasurementMaxAgeMs <= 3600000, "temperatureMeasurementMaxAgeMs must be 1000..3600000");
    REQUIRE(temperatureControlStateMaxAgeMs >= 1000 && temperatureControlStateMaxAgeMs <= 3600000, "temperatureControlStateMaxAgeMs must be 1000..3600000");
    REQUIRE(temperatureSampleIntervalSeconds >= 5 &&
        temperatureSampleIntervalSeconds <= MAX_TEMPERATURE_SAMPLE_INTERVAL_SECONDS, "temperature sampleIntervalSeconds must be 5..3600");
    REQUIRE(temperatureSupportIntervalMinutes >= 1 &&
        temperatureSupportIntervalMinutes <= MAX_TEMPERATURE_SUPPORT_INTERVAL_MINUTES, "temperature supportIntervalMinutes must be 1..10080");
#undef REQUIRE
    error = nullptr;
    return true;
}

bool SensorConfig::operator==(const SensorConfig& other) const
{
    return eventDiagnosticsEnabled == other.eventDiagnosticsEnabled &&
        rawPressureDiagnosticsEnabled == other.rawPressureDiagnosticsEnabled &&
        sampleIntervalMs == other.sampleIntervalMs && calibrationMs == other.calibrationMs &&
        minTriggerDeltaPa == other.minTriggerDeltaPa && noiseFactor == other.noiseFactor &&
        releaseFactor == other.releaseFactor && minDurationMs == other.minDurationMs &&
        maxDurationMs == other.maxDurationMs && refractoryMs == other.refractoryMs &&
        baselineTrackingAlpha == other.baselineTrackingAlpha &&
        bubbleActivityWindowMs == other.bubbleActivityWindowMs &&
        temperatureSendDeltaC == other.temperatureSendDeltaC &&
        remoteLoggingEnabled == other.remoteLoggingEnabled &&
        logLevel == other.logLevel &&
        std::strcmp(remoteLoggingUrl, other.remoteLoggingUrl) == 0 &&
        temperatureHysteresisC == other.temperatureHysteresisC &&
        minimumHeatingOnTimeSeconds == other.minimumHeatingOnTimeSeconds &&
        minimumHeatingOffTimeSeconds == other.minimumHeatingOffTimeSeconds &&
        temperatureMeasurementMaxAgeMs == other.temperatureMeasurementMaxAgeMs &&
        temperatureControlStateMaxAgeMs == other.temperatureControlStateMaxAgeMs &&
        temperatureSampleIntervalSeconds == other.temperatureSampleIntervalSeconds &&
        temperatureSupportIntervalMinutes == other.temperatureSupportIntervalMinutes;
}
