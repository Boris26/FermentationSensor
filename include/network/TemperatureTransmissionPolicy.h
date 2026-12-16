#pragma once
#include <stdint.h>
#include "config/SensorConfig.h"


class TemperatureTransmissionPolicy
{
public:
    explicit TemperatureTransmissionPolicy(
        float sendDeltaC
    );

    bool shouldSend(
        float beerTemperature,
        float ambientTemperature,
        uint32_t nowMs = 0
    ) const;

    void recordQueuedMeasurement(
        float beerTemperature,
        float ambientTemperature,
        uint32_t nowMs = 0
    );

    bool isSupportValueDue(uint32_t nowMs) const;
    void requestCurrentMeasurement();
    void clearCurrentMeasurementRequest() { _currentMeasurementRequested = false; }
    bool isCurrentMeasurementRequested() const;
    void resetRuntimeState();
    void setSupportIntervalMs(uint32_t intervalMs) { _supportIntervalMs = intervalMs; }
    void setSendDeltaC(float sendDeltaC) { _sendDeltaC = sendDeltaC; }

private:
    float _sendDeltaC;
    uint32_t _supportIntervalMs = SensorConfig::DEFAULT_TEMPERATURE_SUPPORT_INTERVAL_MINUTES * 60000U;
    float _lastQueuedBeerTemperature = 0.0f;
    float _lastQueuedAmbientTemperature = 0.0f;
    bool _hasQueuedMeasurement = false;
    bool _currentMeasurementRequested = false;
    uint32_t _lastQueuedAtMs = 0;
};
