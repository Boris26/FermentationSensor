#include "sensors/PressureSensor.h"
#include "network/Log.h"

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
    _lastInitializeMs = millis();
    LOG(DEBUG, "PressureSensor", "PressureSensor: initializing...");

    _readAttempted = false;
    _lastReadValid = false;
    _measurementValid = false;
    _lastReadError = Lwlp5000ReadError::NOT_INITIALIZED;

    const bool initialized = _driver.begin();

    if (!initialized)
    {
        _available = false;

        LOG(ERROR, "PressureSensor", "PressureSensor: initialization failed.");

        return;
    }

    _available = true;
    _initializeRetryMs = 1000;
    _lastReadError = Lwlp5000ReadError::NONE;

    LOG(DEBUG, "PressureSensor", "PressureSensor: ready.");
}

void PressureSensor::updateAvailability()
{
    if (_available || millis() - _lastInitializeMs < _initializeRetryMs) return;
    begin();
    if (!_available) {
        _initializeRetryMs = _initializeRetryMs < 15000 ? _initializeRetryMs * 2 : 30000;
    } else {
        LOG(INFO, "PressureSensor", "PRESSURE_INITIALIZATION_RECOVERED");
        if (_sessionRunning) onSessionRunning();
    }
}


void PressureSensor::update()
{
    updateAvailability();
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

    if (_measurementValid && now - _lastSuccessfulMeasurementMs > measurementMaxAgeMs()) {
        _bubbleDetector.onInvalidSample(now);
    }

    const Lwlp5000Sample sample = _driver.read();
    const bool recovered = _readAttempted && !_lastReadValid && sample.valid;
    const bool newFailure = !_readAttempted || _lastReadValid || _lastReadError != sample.error;
    _readAttempted = true;
    _lastReadValid = sample.valid;
    _measurementValid = sample.valid;
    _lastReadError = sample.error;

    if (!sample.valid) {
        _bubbleDetector.onInvalidSample(now);
        if (newFailure) {
            LOG(ERROR, "PressureSensor", "PRESSURE_READ_FAILED reason=%s", pressureReadErrorName(sample.error));
        }
        if (
            _config.rawPressureDiagnosticsEnabled &&
            sample.error != Lwlp5000ReadError::NONE
        ) {
            LOG(DEBUG, "PressureSensor", "PRESSURE_READ_INVALID,%lu,%s", now, pressureReadErrorName(sample.error));
        }
        return;
    }

    if (recovered) LOG(INFO, "PressureSensor", "PRESSURE_READ_RECOVERED");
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
        LOG(DEBUG, "PressureSensor", "PRESSURE,%lu,%.2f", now, _pressurePa);
    }

    if (_config.eventDiagnosticsEnabled)
    {
        if (!wasCalibrated && _bubbleDetector.isCalibrated())
        {
            LOG(INFO, "BubbleDetector", "PRESSURE_CALIBRATED,baseline=%.2f,noise=%.2f,trigger=%.2f,release=%.2f",
                _bubbleDetector.baselinePa(), _bubbleDetector.noisePa(), _bubbleDetector.triggerDeltaPa(), _bubbleDetector.releaseDeltaPa());
        }

        if (bubbleDetected)
        {
            const BubbleEvent& event =
                _bubbleDetector.lastBubbleEvent();
            LOG(DEBUG, "BubbleDetector", "BUBBLE,%lu,%lu,%.2f",
                static_cast<unsigned long>(event.startedAtMs), static_cast<unsigned long>(event.durationMs), event.peakDeltaPa);
        }

        if (
            _bubbleActivityAggregator.hasCompletedWindow() &&
            _bubbleActivityAggregator.completedWindowRevision() !=
                _diagnosedWindowRevision
        )
        {
            const BubbleActivityWindow& window =
                _bubbleActivityAggregator.completedWindow();
            LOG(DEBUG, "BubbleDetector", "BUBBLE_WINDOW,%lu,%lu,%lu,%.2f",
                static_cast<unsigned long>(window.startedAtMs), static_cast<unsigned long>(window.durationMs),
                static_cast<unsigned long>(window.bubbleCount), window.averagePressureDeltaPa);
            _diagnosedWindowRevision =
                _bubbleActivityAggregator.completedWindowRevision();
        }
    }
}

void PressureSensor::onSessionRunning()
{
    _sessionRunning = true;
    _measurementValid = false;
    if (_available) {
        const unsigned long now = millis();
        _bubbleDetector.onRunning(now);
        _bubbleActivityAggregator.resume(now);
    }
}

void PressureSensor::onSessionPaused()
{
    _sessionRunning = false;
    _measurementValid = false;
    if (_available) {
        const unsigned long now = millis();
        _bubbleDetector.onPaused(now);
        _bubbleActivityAggregator.pause(now);
    }
}

void PressureSensor::onSessionStopped()
{
    _sessionRunning = false;
    if (_bubbleActivityAggregator.isActive() || _bubbleActivityAggregator.hasCompletedWindow()) {
        LOG(WARN, "BubbleDetector", "BUBBLE_WINDOWS_DISCARDED reason=session_reset completed=%u partial=%d",
            static_cast<unsigned>(_bubbleActivityAggregator.completedWindowCount()), _bubbleActivityAggregator.isActive());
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
