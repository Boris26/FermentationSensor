#include "network/TemperatureTransmissionPolicy.h"
#include "config/Config.h"

#include <cmath>

void TemperatureTransmissionPolicy::resetRuntimeState()
{
    _lastQueuedBeerTemperature = 0.0f;
    _lastQueuedAmbientTemperature = 0.0f;
    _lastQueuedMeasurementStartedAtMs = 0;
    _hasQueuedMeasurement = false;
    _currentMeasurementRequested = false;
}

TemperatureTransmissionPolicy::TemperatureTransmissionPolicy(
    float sendDeltaC
)
    : _sendDeltaC(sendDeltaC)
{
}


bool TemperatureTransmissionPolicy::shouldSend(
    float beerTemperature,
    float ambientTemperature,
    uint32_t measurementStartedAtMs
) const
{
    if (
        !_hasQueuedMeasurement ||
        _currentMeasurementRequested ||
        isHeartbeatDue(measurementStartedAtMs)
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
    uint32_t measurementStartedAtMs
)
{
    _lastQueuedBeerTemperature =
        beerTemperature;

    _lastQueuedAmbientTemperature =
        ambientTemperature;

    _hasQueuedMeasurement = true;
    _lastQueuedMeasurementStartedAtMs = measurementStartedAtMs;
    clearCurrentMeasurementRequest();
}


void TemperatureTransmissionPolicy::requestCurrentMeasurement()
{
    _currentMeasurementRequested = true;
}

void TemperatureTransmissionPolicy::clearCurrentMeasurementRequest()
{
    _currentMeasurementRequested = false;
}

bool TemperatureTransmissionPolicy::isCurrentMeasurementRequested() const
{
    return _currentMeasurementRequested;
}

bool TemperatureTransmissionPolicy::isHeartbeatDue(uint32_t measurementStartedAtMs) const
{
    return _hasQueuedMeasurement &&
        measurementStartedAtMs - _lastQueuedMeasurementStartedAtMs >= TEMPERATURE_HEARTBEAT_MS;
}
