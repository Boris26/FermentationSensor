#pragma once

#include <stdint.h>

class TemperatureTransmissionPolicy
{
public:
    explicit TemperatureTransmissionPolicy(
        float sendDeltaC
    );

    bool shouldSend(
        float beerTemperature,
        float ambientTemperature,
        uint32_t measurementStartedAtMs
    ) const;

    void recordQueuedMeasurement(
        float beerTemperature,
        float ambientTemperature,
        uint32_t measurementStartedAtMs
    );

    void requestCurrentMeasurement();
    void clearCurrentMeasurementRequest();
    bool isCurrentMeasurementRequested() const;
    bool isHeartbeatDue(uint32_t measurementStartedAtMs) const;
    void resetRuntimeState();
    void setSendDeltaC(float sendDeltaC) { _sendDeltaC = sendDeltaC; }

private:
    float _sendDeltaC;
    uint32_t _lastQueuedMeasurementStartedAtMs = 0;
    float _lastQueuedBeerTemperature = 0.0f;
    float _lastQueuedAmbientTemperature = 0.0f;
    bool _hasQueuedMeasurement = false;
    bool _currentMeasurementRequested = false;
};
