#pragma once

#include <stdint.h>

class MeasurementOutbox;
class MeasurementSequenceSource;
class PressureSensor;
class ServerClient;
class String;

class MeasurementTransport
{
public:
    MeasurementTransport(
        ServerClient& serverClient,
        MeasurementOutbox& outbox,
        PressureSensor& pressureSensor,
        MeasurementSequenceSource& sequenceSource
    );

    void update(bool sequenceReady);
    bool bufferTemperature(
        float beerTemperature,
        float ambientTemperature,
        uint32_t measuredAtMs,
        bool startsNewSegment = false
    );
    bool lastTemperatureIsEquivalent(float beer, float ambient) const;
    void sendRequestedTemperature(
        const String& requestId,
        float beer,
        bool beerValid,
        float ambient,
        bool ambientValid,
        const char* assignmentId = "",
        bool startsNewSegment = false
    );
    void resetRuntimeState();

private:
    void printOverflowIfChanged(uint32_t previousDroppedCount) const;
    void printBuffered() const;

    ServerClient& _serverClient;
    MeasurementOutbox& _outbox;
    PressureSensor& _pressureSensor;
    MeasurementSequenceSource& _sequenceSource;
    uint32_t _reportedBubbleWindowDrops = 0;
    uint32_t _reportedUnobservedWindows = 0;
};
