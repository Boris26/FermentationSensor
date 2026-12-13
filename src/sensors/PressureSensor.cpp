#include "sensors/PressureSensor.h"
#include "network/SerialLogger.h"

#include <Arduino.h>
#include <Wire.h>

namespace
{
    PressureBubbleConfig defaultPressureConfig()
    {
        const SensorConfig config = SensorConfig::defaults();
        return {config.calibrationMs, config.minTriggerDeltaPa, config.noiseFactor,
            config.releaseFactor, config.minDurationMs, config.maxDurationMs,
            config.refractoryMs, config.baselineTrackingAlpha};
    }

    const char* pressureReadErrorName(Lwlp5000ReadError error)
    {
        switch (error) {
            case Lwlp5000ReadError::NONE: return "NONE";
            case Lwlp5000ReadError::NOT_INITIALIZED: return "NOT_INITIALIZED";
            case Lwlp5000ReadError::COMMAND_FAILED: return "COMMAND_FAILED";
            case Lwlp5000ReadError::SHORT_READ: return "SHORT_READ";
            case Lwlp5000ReadError::INCOMPLETE_READ: return "INCOMPLETE_READ";
        }
        return "UNKNOWN";
    }
}

PressureSensor::PressureSensor()
    : _driver(Wire), _bubbleDetector(defaultPressureConfig()),
    _bubbleActivityAggregator(SensorConfig::defaults().bubbleActivityWindowMs)
{
}

void PressureSensor::applyConfig(const SensorConfig& config)
{
    _measurementValid = false;
    _config = config;
    _bubbleDetector.reconfigure({config.calibrationMs, config.minTriggerDeltaPa,
        config.noiseFactor, config.releaseFactor, config.minDurationMs,
        config.maxDurationMs, config.refractoryMs, config.baselineTrackingAlpha});
    _bubbleActivityAggregator.reconfigure(config.bubbleActivityWindowMs);
    _diagnosedWindowRevision = 0;
    _lastReadMs = 0;
}


void PressureSensor::begin()
{
    Serial.println(
        "PressureSensor: initializing..."
    );

    _readAttempted = false;
    _lastReadValid = false;
    _measurementValid = false;
    _lastReadError = Lwlp5000ReadError::NOT_INITIALIZED;

    const bool initialized = _driver.begin();

    if (!initialized)
    {
        _available = false;

        Serial.println("PressureSensor: initialization failed.");

        return;
    }

    _available = true;
    _lastReadError = Lwlp5000ReadError::NONE;

    Serial.println(
        "PressureSensor: ready."
    );
}


void PressureSensor::update()
{
    if (!_available)
    {
        return;
    }

    const unsigned long now =
        millis();

    if (
        now - _lastReadMs < _config.sampleIntervalMs
    )
    {
        return;
    }

    _lastReadMs = now;

    const Lwlp5000Sample sample = _driver.read();
    _readAttempted = true;
    _lastReadValid = sample.valid;
    _measurementValid = sample.valid;
    _lastReadError = sample.error;

    if (!sample.valid) {
        if (
            _config.rawPressureDiagnosticsEnabled &&
            sample.error != Lwlp5000ReadError::NONE
        ) {
            Serial.print("PRESSURE_READ_INVALID,");
            Serial.print(now);
            Serial.print(',');
            Serial.println(pressureReadErrorName(sample.error));
        }
        return;
    }

    _pressurePa = sample.pressurePa;
    _lastSuccessfulMeasurementMs = millis();

    const bool wasCalibrated =
        _bubbleDetector.isCalibrated();

    const bool bubbleDetected =
        _bubbleDetector.processSample(now, _pressurePa);

    if (!wasCalibrated && _bubbleDetector.isCalibrated()) {
        _bubbleActivityAggregator.start(now);
    } else {
        // Advance the window before assigning an event recognized at `now`.
        // Thus a boundary event belongs only to the newly started window.
        _bubbleActivityAggregator.update(now);
        _bubbleActivityAggregator.recordPressureDelta(
            _pressurePa - _bubbleDetector.calibratedBaselinePa()
        );
    }

    if (bubbleDetected) _bubbleActivityAggregator.recordBubble();

    if (_config.rawPressureDiagnosticsEnabled)
    {
        Serial.print("PRESSURE,");
        Serial.print(now);
        Serial.print(',');
        Serial.println(_pressurePa, 2);
    }

    if (_config.eventDiagnosticsEnabled)
    {
        if (!wasCalibrated && _bubbleDetector.isCalibrated())
        {
            Serial.print("PRESSURE_CALIBRATED,baseline=");
            Serial.print(_bubbleDetector.baselinePa(), 2);
            Serial.print(",noise=");
            Serial.print(_bubbleDetector.noisePa(), 2);
            Serial.print(",trigger=");
            Serial.print(_bubbleDetector.triggerDeltaPa(), 2);
            Serial.print(",release=");
            Serial.println(_bubbleDetector.releaseDeltaPa(), 2);
        }

        if (bubbleDetected)
        {
            const BubbleEvent& event =
                _bubbleDetector.lastBubbleEvent();
            Serial.print("BUBBLE,");
            Serial.print(event.startedAtMs);
            Serial.print(',');
            Serial.print(event.durationMs);
            Serial.print(',');
            Serial.println(event.peakDeltaPa, 2);
        }

        if (
            _bubbleActivityAggregator.hasCompletedWindow() &&
            _bubbleActivityAggregator.completedWindowRevision() !=
                _diagnosedWindowRevision
        )
        {
            const BubbleActivityWindow& window =
                _bubbleActivityAggregator.completedWindow();
            Serial.print("BUBBLE_WINDOW,");
            Serial.print(window.startedAtMs);
            Serial.print(',');
            Serial.print(window.durationMs);
            Serial.print(',');
            Serial.print(window.bubbleCount);
            Serial.print(',');
            Serial.println(window.averagePressureDeltaPa, 2);
            _diagnosedWindowRevision =
                _bubbleActivityAggregator.completedWindowRevision();
        }
    }
}

void PressureSensor::onSessionRunning()
{
    _measurementValid = false;
    if (_available) {
        const unsigned long now = millis();
        _bubbleDetector.onRunning(now);
        _bubbleActivityAggregator.resume(now);
    }
}

void PressureSensor::onSessionPaused()
{
    _measurementValid = false;
    if (_available) {
        const unsigned long now = millis();
        _bubbleDetector.onPaused(now);
        _bubbleActivityAggregator.pause(now);
    }
}

void PressureSensor::onSessionStopped()
{
    if (_bubbleActivityAggregator.isActive() || _bubbleActivityAggregator.hasCompletedWindow()) {
        Serial.print("BUBBLE_WINDOWS_DISCARDED warning reason=session_reset completed=");
        Serial.print(_bubbleActivityAggregator.completedWindowCount());
        Serial.print(" partial="); Serial.println(_bubbleActivityAggregator.isActive() ? 1 : 0);
    }
    _measurementValid = false;
    _bubbleDetector.resetSession();
    _bubbleActivityAggregator.reset();
    _diagnosedWindowRevision = 0;
    _lastReadMs = 0;
    _pressurePa = 0.0f;
}


bool PressureSensor::isAvailable() const
{
    return _available;
}

bool PressureSensor::hasFreshMeasurement(unsigned long nowMs) const
{
    return _available && _measurementValid &&
        nowMs - _lastSuccessfulMeasurementMs <= measurementMaxAgeMs();
}

unsigned long PressureSensor::lastSuccessfulMeasurementMs() const
{
    return _lastSuccessfulMeasurementMs;
}

unsigned long PressureSensor::measurementMaxAgeMs() const
{
    // Allow two missed sample slots and normal loop jitter, without extending
    // the configured sampling cadence. A read error invalidates immediately.
    return 3UL * _config.sampleIntervalMs;
}


float PressureSensor::getPressurePa() const
{
    return _pressurePa;
}

bool PressureSensor::hasReadAttempted() const
{
    return _readAttempted;
}

bool PressureSensor::isLastReadValid() const
{
    return _readAttempted && _lastReadValid;
}

const char* PressureSensor::getLastReadErrorName() const
{
    return pressureReadErrorName(_lastReadError);
}

bool PressureSensor::hasCompletedBubbleActivityWindow() const
{
    return _bubbleActivityAggregator.hasCompletedWindow();
}

const BubbleActivityWindow&
PressureSensor::completedBubbleActivityWindow() const
{
    return _bubbleActivityAggregator.completedWindow();
}

void PressureSensor::acknowledgeCompletedBubbleActivityWindow()
{
    _bubbleActivityAggregator.acknowledgeCompletedWindow();
}

uint32_t PressureSensor::droppedBubbleActivityWindowCount() const
{
    return _bubbleActivityAggregator.droppedWindowCount();
}

uint32_t PressureSensor::unobservedBubbleActivityWindowCount() const
{
    return _bubbleActivityAggregator.unobservedWindowCount();
}
