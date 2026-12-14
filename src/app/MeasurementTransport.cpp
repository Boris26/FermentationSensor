#include <Arduino.h>

#include "app/MeasurementTransport.h"
#include "network/MeasurementOutbox.h"
#include "network/ServerClient.h"
#include "network/Log.h"
#include "sensors/PressureSensor.h"

namespace
{
const char* measurementTypeName(MeasurementType type)
{
    return type == MeasurementType::TEMPERATURE
        ? "TEMPERATURE" : "BUBBLE_ACTIVITY";
}
}

MeasurementTransport::MeasurementTransport(
    ServerClient& serverClient,
    MeasurementOutbox& outbox,
    PressureSensor& pressureSensor,
    MeasurementSequenceSource& sequenceSource
) : _serverClient(serverClient), _outbox(outbox), _pressureSensor(pressureSensor),
    _sequenceSource(sequenceSource)
{
}

void MeasurementTransport::printOverflowIfChanged(
    uint32_t previousDroppedCount
) const
{
    if (_outbox.droppedCount() == previousDroppedCount) return;
    LOG(WARN, "MeasurementTransport", "MEASUREMENT_OUTBOX_OVERFLOW,%s,%lu,%lu,reason=DROP_OLDEST,queueSize=%u",
        measurementTypeName(_outbox.lastDroppedType()), static_cast<unsigned long>(_outbox.lastDroppedSequence()),
        static_cast<unsigned long>(_outbox.droppedCount()), static_cast<unsigned>(_outbox.size()));
}

void MeasurementTransport::printBuffered() const
{
    const OutboxEntry& entry = _outbox.back();
    LOG(DEBUG, "MeasurementTransport", "MEASUREMENT_BUFFERED,%s,%lu,%u",
        measurementTypeName(entry.type), static_cast<unsigned long>(entry.sequence), static_cast<unsigned>(_outbox.size()));
}

bool MeasurementTransport::bufferTemperature(
    float beer, float ambient,
    uint32_t measuredAtMs
)
{
    const uint32_t previousDroppedCount = _outbox.droppedCount();
    const uint32_t pressureAgeMs = measuredAtMs -
        static_cast<uint32_t>(_pressureSensor.lastSuccessfulMeasurementMs());
    const uint32_t maxAgeMs = _pressureSensor.measurementMaxAgeMs();
    const bool pressureValid = _pressureSensor.hasFreshMeasurement(millis()) &&
        pressureAgeMs <= maxAgeMs;
    if (!_outbox.enqueueTemperature(
        beer, ambient, pressureValid, _pressureSensor.getPressurePa(), measuredAtMs,
        pressureValid ? maxAgeMs - pressureAgeMs : 0
    )) return false;
    printOverflowIfChanged(previousDroppedCount);
    printBuffered();
    return true;
}

bool MeasurementTransport::lastTemperatureIsEquivalent(
    float beer, float ambient
) const
{
    return _outbox.backIsEquivalentTemperature(beer, ambient);
}

void MeasurementTransport::sendRequestedTemperature(
    const String& requestId,
    float beer,
    bool beerValid,
    float ambient,
    bool ambientValid
)
{
    OutboxEntry measurement = {};
    if (!_sequenceSource.next(measurement.sequence)) {
        _serverClient.sendTemperatureRequestError(requestId, "MEASUREMENT_UNAVAILABLE");
        return;
    }
    measurement.type = MeasurementType::TEMPERATURE;
    measurement.capturedAtMs = static_cast<uint32_t>(millis());
    measurement.payload.temperature = {
        beerValid ? beer : 0.0f,
        ambientValid ? ambient : 0.0f,
        _pressureSensor.getPressurePa(),
        _pressureSensor.hasFreshMeasurement(millis()),
        beerValid,
        ambientValid,
        0
    };
    if (measurement.payload.temperature.pressureAvailable) {
        measurement.payload.temperature.pressureValidForMs =
            _pressureSensor.measurementMaxAgeMs() -
            (measurement.capturedAtMs -
             static_cast<uint32_t>(_pressureSensor.lastSuccessfulMeasurementMs()));
    }
    // Delivery belongs to this socket session and has no outbox retry.
    _serverClient.sendMeasurement(measurement, static_cast<uint32_t>(millis()), requestId);
}

void MeasurementTransport::resetRuntimeState()
{
    if (!_outbox.empty()) {
        // A bounded summary avoids a long serial burst for a full outbox.
        LOG(WARN, "MeasurementTransport", "MEASUREMENT_OUTBOX_DISCARDED reason=session_reset count=%u firstSequence=%lu lastSequence=%lu",
            static_cast<unsigned>(_outbox.size()), static_cast<unsigned long>(_outbox.front().sequence),
            static_cast<unsigned long>(_outbox.back().sequence));
    }
    _outbox.resetRuntimeState();
    _reportedBubbleWindowDrops = 0;
    _reportedUnobservedWindows = 0;
}

void MeasurementTransport::update(bool sequenceReady)
{
    uint32_t acknowledgedSequence = 0;
    if (_serverClient.takeMeasurementAcknowledgement(acknowledgedSequence)) {
        if (_outbox.acknowledge(acknowledgedSequence)) {
            LOG(DEBUG, "MeasurementTransport", "MEASUREMENT_ACK,%lu,%u",
                static_cast<unsigned long>(acknowledgedSequence), static_cast<unsigned>(_outbox.size()));
        } else {
            LOG(DEBUG, "MeasurementTransport", "MEASUREMENT_ACK_IGNORED,%lu", static_cast<unsigned long>(acknowledgedSequence));
        }
    }

    const uint32_t droppedWindows = _pressureSensor.droppedBubbleActivityWindowCount();
    if (droppedWindows != _reportedBubbleWindowDrops) {
        LOG(WARN, "BubbleDetector", "BUBBLE_WINDOW_OVERFLOW,%lu", static_cast<unsigned long>(droppedWindows));
        _reportedBubbleWindowDrops = droppedWindows;
    }
    const uint32_t unobservedWindows = _pressureSensor.unobservedBubbleActivityWindowCount();
    if (unobservedWindows != _reportedUnobservedWindows) {
        LOG(WARN, "BubbleDetector", "BUBBLE_WINDOW_UNOBSERVED,%lu", static_cast<unsigned long>(unobservedWindows));
        _reportedUnobservedWindows = unobservedWindows;
    }

    // Apply backpressure instead of evicting an outbox entry for each window.
    // The aggregator retains valid windows until enqueue succeeds.
    while (sequenceReady && !_outbox.full() &&
           _pressureSensor.hasCompletedBubbleActivityWindow()) {
        const auto& window = _pressureSensor.completedBubbleActivityWindow();
        if (const char* reason = MeasurementOutbox::bubbleActivityRejectionReason(window)) {
            LOG(WARN, "MeasurementTransport", "BUBBLE_WINDOW_DISCARDED,%lu,%s",
                static_cast<unsigned long>(window.completedAtMs), reason);
            _pressureSensor.acknowledgeCompletedBubbleActivityWindow();
            continue;
        }
        const uint32_t previousDroppedCount = _outbox.droppedCount();
        if (_outbox.enqueueBubbleActivity(window)) {
            _pressureSensor.acknowledgeCompletedBubbleActivityWindow();
            printOverflowIfChanged(previousDroppedCount);
            printBuffered();
        } else break;
    }

    const bool connected = _serverClient.isConnected();
    const bool registered = _serverClient.isRegistered();
    if (!connected || !registered) {
        _outbox.onTransportUnavailable();
        return;
    }
    const unsigned long now = millis();
    if (!_outbox.shouldSend(connected, registered, now)) return;

    const OutboxEntry& pending = _outbox.front();
    const bool retry = _outbox.isRetry();
    if (_serverClient.sendMeasurement(pending, static_cast<uint32_t>(now))) {
        _outbox.recordSuccessfulSend(now);
        LOG(DEBUG, "MeasurementTransport", "%s%s,%lu,%lu", retry ? "MEASUREMENT_RETRY," : "MEASUREMENT_SENT,",
            measurementTypeName(pending.type), static_cast<unsigned long>(pending.sequence),
            static_cast<unsigned long>(pending.ageSeconds(static_cast<uint32_t>(now))));
    }
}
