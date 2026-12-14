#include "network/TemperatureTransmissionPolicy.h"

void TemperatureTransmissionPolicy::resetRuntimeState()
{
    _lastQueuedBeerTemperature = 0.0f;
    _lastQueuedAmbientTemperature = 0.0f;
    _hasQueuedMeasurement = false;
    _currentMeasurementRequested = false;
    _lastQueuedAtMs = 0;
}

#include <cmath>


TemperatureTransmissionPolicy::TemperatureTransmissionPolicy(
    float sendDeltaC
)
    : _sendDeltaC(sendDeltaC)
{
}


bool TemperatureTransmissionPolicy::shouldSend(
    float beerTemperature,
    float ambientTemperature,
    uint32_t nowMs
) const
{
    if (
        !_hasQueuedMeasurement ||
        // Reserve one normal 60 s acquisition cycle plus 5 s loop jitter so a
        // sample just before the deadline cannot defer the heartbeat to minute 6.
        _currentMeasurementRequested || nowMs - _lastQueuedAtMs >= 235000U
    ) {
        return true;
    }

    return
        std::fabs(
            beerTemperature -
            _lastQueuedBeerTemperature
        ) >= _sendDeltaC ||
        std::fabs(
            ambientTemperature -
            _lastQueuedAmbientTemperature
        ) >= _sendDeltaC;
}


void TemperatureTransmissionPolicy::recordQueuedMeasurement(
    float beerTemperature,
    float ambientTemperature,
    uint32_t nowMs
)
{
    _lastQueuedBeerTemperature =
        beerTemperature;

    _lastQueuedAmbientTemperature =
        ambientTemperature;

    _hasQueuedMeasurement = true;
    _lastQueuedAtMs = nowMs;
    _currentMeasurementRequested = false;
}


void TemperatureTransmissionPolicy::requestCurrentMeasurement()
{
    _currentMeasurementRequested = true;
}

bool TemperatureTransmissionPolicy::isCurrentMeasurementRequested() const
{
    return _currentMeasurementRequested;
}
