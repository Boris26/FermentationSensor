#include <Arduino.h>

#include "app/MeasurementTransport.h"
#include "network/MeasurementOutbox.h"
#include "network/ServerClient.h"
#include "network/Log.h"
#include "sensors/PressureSensor.h"
#include <cstring>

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
    LOG(WARN, "MeasurementTransport", "MEASUREMENT_OUTBOX_OVERFLOW,%s,%lu,%lu",
        measurementTypeName(_outbox.lastDroppedType()), static_cast<unsigned long>(_outbox.lastDroppedSequence()),
        static_cast<unsigned long>(_outbox.droppedCount()));
}

void MeasurementTransport::printBuffered() const
{
    const OutboxEntry& entry = _outbox.back();
    LOG(DEBUG, "MeasurementTransport", "MEASUREMENT_BUFFERED,%s,%lu,%u",
        measurementTypeName(entry.type), static_cast<unsigned long>(entry.sequence), static_cast<unsigned>(_outbox.size()));
}

bool MeasurementTransport::bufferTemperature(
    float beer, float ambient,
    uint32_t measuredAtMs,
    bool startsNewSegment
)
{
    if (_serverClient.measurementProtocolV2() && _serverClient.assignmentId().isEmpty()) return false;
    const uint32_t previousDroppedCount = _outbox.droppedCount();
    const uint32_t pressureAgeMs = measuredAtMs -
        static_cast<uint32_t>(_pressureSensor.lastSuccessfulMeasurementMs());
    const uint32_t maxAgeMs = _pressureSensor.measurementMaxAgeMs();
    const bool pressureValid = _pressureSensor.hasFreshMeasurement(millis()) &&
        pressureAgeMs <= maxAgeMs;
    if (!_outbox.enqueueTemperature(
        beer, ambient, pressureValid, _pressureSensor.getPressurePa(), measuredAtMs,
        pressureValid ? maxAgeMs - pressureAgeMs : 0,
        _serverClient.assignmentId().c_str(), startsNewSegment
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
    bool ambientValid,
    const char* assignmentId,
    bool startsNewSegment
)
{
    OutboxEntry measurement = {};
    if (!_sequenceSource.next(measurement.sequence)) {
        _serverClient.sendTemperatureRequestError(requestId, "MEASUREMENT_UNAVAILABLE");
        return;
    }
    measurement.type = MeasurementType::TEMPERATURE;
    std::strncpy(measurement.assignmentId, assignmentId, sizeof(measurement.assignmentId) - 1);
    measurement.startsNewSegment = startsNewSegment;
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
    String acknowledgedAssignment;
    if (_serverClient.takeMeasurementAcknowledgement(acknowledgedSequence, &acknowledgedAssignment)) {
        const bool matchingContext = !_serverClient.measurementProtocolV2() ||
            (!_outbox.empty() && acknowledgedAssignment == String(_outbox.front().assignmentId));
        if (matchingContext && _outbox.acknowledge(acknowledgedSequence)) {
            LOG(DEBUG, "MeasurementTransport", "MEASUREMENT_ACK,%lu,%u",
                static_cast<unsigned long>(acknowledgedSequence), static_cast<unsigned>(_outbox.size()));
        } else {
            LOG(DEBUG, "MeasurementTransport", "MEASUREMENT_ACK_IGNORED,%lu", static_cast<unsigned long>(acknowledgedSequence));
        }
    }

    uint32_t rejectedSequence = 0;
    String rejectedAssignment, rejectionCode;
    if (_serverClient.takeMeasurementRejection(rejectedSequence, rejectedAssignment, rejectionCode)) {
        if (!_outbox.empty() && rejectedSequence == _outbox.front().sequence &&
            rejectedAssignment == String(_outbox.front().assignmentId)) {
            _serverClient.recordMeasurementRejection(rejectedSequence, rejectionCode);
            _outbox.acknowledge(rejectedSequence);
        } else LOG(WARN, "MeasurementTransport", "MEASUREMENT_REJECT_IGNORED sequence=%lu", static_cast<unsigned long>(rejectedSequence));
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
    // The aggregator retains ownership until enqueue has actually succeeded.
    while (sequenceReady && !_outbox.full() &&
           (!_serverClient.measurementProtocolV2() || !_serverClient.assignmentId().isEmpty()) &&
           _pressureSensor.hasCompletedBubbleActivityWindow()) {
        const uint32_t previousDroppedCount = _outbox.droppedCount();
        if (_outbox.enqueueBubbleActivity(
            _pressureSensor.completedBubbleActivityWindow(), _serverClient.assignmentId().c_str()
        )) {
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
