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
        uint32_t nowMs = 0
    ) const;

    void recordQueuedMeasurement(
        float beerTemperature,
        float ambientTemperature,
        uint32_t nowMs = 0
    );

    void requestCurrentMeasurement();
    bool isCurrentMeasurementRequested() const;
    void resetRuntimeState();
    void setSendDeltaC(float sendDeltaC) { _sendDeltaC = sendDeltaC; }

private:
    float _sendDeltaC;
    float _lastQueuedBeerTemperature = 0.0f;
    float _lastQueuedAmbientTemperature = 0.0f;
    bool _hasQueuedMeasurement = false;
    bool _currentMeasurementRequested = false;
    uint32_t _lastQueuedAtMs = 0;
};
