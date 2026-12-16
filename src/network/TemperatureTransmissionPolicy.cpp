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
        _currentMeasurementRequested || isSupportValueDue(nowMs)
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


bool TemperatureTransmissionPolicy::isSupportValueDue(uint32_t nowMs) const
{
    return _hasQueuedMeasurement && nowMs - _lastQueuedAtMs >= _supportIntervalMs;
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
