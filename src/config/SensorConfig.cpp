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
    c.extendedRemoteLogging = DEFAULT_EXTENDED_REMOTE_LOGGING;
    strncpy(c.remoteLoggingUrl, DEFAULT_REMOTE_LOGGING_URL, sizeof(c.remoteLoggingUrl) - 1);
    c.remoteLoggingUrl[sizeof(c.remoteLoggingUrl) - 1] = '\0';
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
    REQUIRE(bubbleActivityWindowMs > 0 && bubbleActivityWindowMs <= 3600000, "windowMs must be 1..3600000");
    REQUIRE(std::isfinite(temperatureSendDeltaC) && temperatureSendDeltaC > 0 && temperatureSendDeltaC <= 50, "sendDeltaC must be finite and 0..50");
    REQUIRE(remoteLoggingUrl[0] != '\0', "remoteLoggingUrl must not be empty");
    REQUIRE(std::strncmp(remoteLoggingUrl, "http://", 7) == 0, "remoteLoggingUrl must use http://");
    REQUIRE(std::strlen(remoteLoggingUrl) < REMOTE_LOGGING_URL_LENGTH, "remoteLoggingUrl is too long");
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
        extendedRemoteLogging == other.extendedRemoteLogging &&
        std::strcmp(remoteLoggingUrl, other.remoteLoggingUrl) == 0;
}
