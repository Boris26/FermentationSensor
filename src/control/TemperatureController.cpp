#include <Arduino.h>
#include <cmath>
#include "control/TemperatureController.h"
#include "network/Log.h"

TemperatureController::TemperatureController(IHeatingActuator& actuator)
    : _actuator(actuator)
{
}

void TemperatureController::begin()
{
    const bool initial = !_begun;
    _begun = true;
    _heatingRequested = false;
    _lastHeatingOffMs = millis();
    _actuator.setHeating(false);
    if (initial) logDecision(LogLevel::INFO, "Temperature controller initialized", "NO_CONTROL_STATE");
}

void TemperatureController::applyConfig(const SensorConfig& config)
{
    _config = config;
}

void TemperatureController::setGatewaySession(uint32_t generation, bool registered)
{
    const bool newSession = !_gatewaySessionKnown || generation != _connectionGeneration;
    if (newSession || !registered) {
        clearControlState();
        const unsigned long now = millis();
        if (_heatingRequested) {
            stopHeating(now, registered ? "GATEWAY_SESSION_CHANGED" : "GATEWAY_DISCONNECTED", true);
        }
    }
    if (newSession) {
        _hasControlSequence = false;
        _latestControlSequence = 0;
    }
    _connectionGeneration = generation;
    _gatewaySessionKnown = true;
    _gatewayRegistered = registered;
}

bool TemperatureController::setControlState(const TemperatureControlState& state)
{
    if (!_gatewayRegistered || state.connectionGeneration != _connectionGeneration ||
        (_hasControlSequence && state.sequence <= _latestControlSequence)) return false;
    const bool enabledChanged = !_hasControlState || _controlState.controlEnabled != state.controlEnabled;
    const bool sameTarget = _controlState.targetTemperatureC == state.targetTemperatureC ||
        (std::isnan(_controlState.targetTemperatureC) && std::isnan(state.targetTemperatureC));
    const bool targetChanged = !_hasControlState || _controlState.targetTemperatureValid != state.targetTemperatureValid ||
        (state.targetTemperatureValid && !sameTarget);
    _controlState = state;
    _hasControlState = true;
    _latestControlSequence = state.sequence;
    _hasControlSequence = true;
    if (enabledChanged) {
        logDecision(LogLevel::INFO, state.controlEnabled ? "Temperature control enabled" : "Temperature control disabled",
                    state.controlEnabled ? "CONTROL_ENABLED" : "CONTROL_DISABLED");
    }
    if (targetChanged) {
        logDecision(LogLevel::INFO, "Target temperature changed", "TARGET_CHANGED");
    }
    return true;
}

void TemperatureController::clearControlState()
{
    _controlState = TemperatureControlState{};
    _hasControlState = false;
}

void TemperatureController::setBeerTemperature(float temperatureC, bool valid, unsigned long receivedAtMs)
{
    TemperatureSensorSnapshot sensor;
    sensor.connection = SensorConnectionState::CONNECTED;
    sensor.measurement = valid ? TemperatureMeasurementState::VALID : TemperatureMeasurementState::INVALID_VALUE;
    sensor.lastValid = {temperatureC, valid, static_cast<uint32_t>(receivedAtMs), nullptr};
    setBeerTemperature(sensor);
}

void TemperatureController::setBeerTemperature(const TemperatureSensorSnapshot& sensor)
{
    _hasBeerTemperature = true;
    _beerTemperatureC = sensor.currentTemperature();
    _beerMeasurement = sensor.measurement;
    _beerConnection = sensor.connection;
    _beerTemperatureReceivedAtMs = sensor.lastValid.atMs;
}

void TemperatureController::logDecision(LogLevel level, const char* event, const char* reason) const
{
    if (!Log::enabled(level)) return;
    char current[48] = "unavailable";
    char target[48] = "unavailable";
    if (_hasBeerTemperature && _beerMeasurement == TemperatureMeasurementState::VALID &&
        _beerConnection != SensorConnectionState::DISCONNECTED && std::isfinite(_beerTemperatureC) &&
        uint32_t(millis() - _beerTemperatureReceivedAtMs) <= _config.temperatureMeasurementMaxAgeMs) {
        std::snprintf(current, sizeof(current), "%.1f°C", _beerTemperatureC);
    }
    if (_hasControlState && _controlState.targetTemperatureValid && std::isfinite(_controlState.targetTemperatureC)) {
        std::snprintf(target, sizeof(target), "%.1f°C", _controlState.targetTemperatureC);
    }
    char sequence[11] = "none";
    if (_hasControlState) {
        std::snprintf(sequence, sizeof(sequence), "%lu", static_cast<unsigned long>(_controlState.sequence));
    }
    Log::format(level, "TemperatureController",
                "%s, current=%s, target=%s, heating_requested=%s, control_enabled=%s, sequence=%s, reason=%s",
                event, current, target, _heatingRequested ? "ON" : "OFF",
                _hasControlState && _controlState.controlEnabled ? "true" : "false", sequence, reason);
}

void TemperatureController::applyHeating(bool enabled, unsigned long nowMs, const char* reason)
{
    if (enabled == _heatingRequested) return;
    _heatingRequested = enabled;
    if (enabled) _lastHeatingOnMs = nowMs;
    else _lastHeatingOffMs = nowMs;
    _actuator.setHeating(enabled);
    logDecision(LogLevel::INFO, enabled ? "Heating requested: ON" : "Heating requested: OFF", reason);
}

void TemperatureController::stopHeating(unsigned long nowMs, const char* reason, bool safety)
{
    const bool wasHeating = _heatingRequested;
    applyHeating(false, nowMs, reason);
    if (_lastOffReason == reason || (_lastOffReason && std::strcmp(_lastOffReason, reason) == 0)) return;
    _lastOffReason = reason;
    if (safety) {
        logDecision(LogLevel::WARN, "Heating blocked", reason);
    } else if (!wasHeating) {
        logDecision(LogLevel::INFO, "Heating blocked", reason);
    }
}

void TemperatureController::update(unsigned long nowMs, bool measurementPaused, bool gatewayConnected)
{
    if (!_begun) {
        _safetyReason = HeatingSafetyReason::NOT_STARTED;
        stopHeating(nowMs, "NOT_STARTED", false);
        return;
    }

    if (!gatewayConnected) {
        setGatewaySession(_connectionGeneration, false);
        _safetyReason = HeatingSafetyReason::GATEWAY_DISCONNECTED;
        stopHeating(nowMs, "GATEWAY_DISCONNECTED", true);
        return;
    }
    if (measurementPaused) {
        _safetyReason = HeatingSafetyReason::MEASUREMENT_PAUSED;
        stopHeating(nowMs, "MEASUREMENT_INACTIVE", false);
        return;
    }
    if (!_hasControlState) {
        _safetyReason = HeatingSafetyReason::CONTROL_DISABLED;
        stopHeating(nowMs, "NO_CONTROL_STATE", false);
        return;
    }
    if (nowMs - _controlState.receivedAtMs > _config.temperatureControlStateMaxAgeMs) {
        _safetyReason = HeatingSafetyReason::CONTROL_STATE_STALE;
        stopHeating(nowMs, "CONTROL_STATE_EXPIRED", true);
        return;
    }
    if (!_controlState.controlEnabled) {
        _safetyReason = HeatingSafetyReason::CONTROL_DISABLED;
        stopHeating(nowMs, "CONTROL_DISABLED", false);
        return;
    }
    if (!_controlState.targetTemperatureValid) {
        _safetyReason = HeatingSafetyReason::TARGET_MISSING;
        stopHeating(nowMs, "NO_TARGET", true);
        return;
    }
    if (!std::isfinite(_controlState.targetTemperatureC) ||
        _controlState.targetTemperatureC < -50.0f || _controlState.targetTemperatureC > 100.0f) {
        _safetyReason = HeatingSafetyReason::TARGET_INVALID;
        stopHeating(nowMs, "INVALID_TARGET", true);
        return;
    }
    if (!_hasBeerTemperature) {
        _safetyReason = HeatingSafetyReason::BEER_TEMPERATURE_MISSING;
        stopHeating(nowMs, "NO_TEMPERATURE", true);
        return;
    }
    if (_beerConnection == SensorConnectionState::NOT_CONFIGURED) {
        _safetyReason = HeatingSafetyReason::BEER_SENSOR_NOT_CONFIGURED;
        stopHeating(nowMs, "BEER_SENSOR_NOT_CONFIGURED", true);
        return;
    }
    if (_beerConnection == SensorConnectionState::DISCONNECTED) {
        _safetyReason = HeatingSafetyReason::BEER_SENSOR_DISCONNECTED;
        stopHeating(nowMs, "BEER_SENSOR_DISCONNECTED", true);
        return;
    }
    if (_beerMeasurement == TemperatureMeasurementState::STALE ||
        (_beerMeasurement == TemperatureMeasurementState::VALID &&
         uint32_t(nowMs - _beerTemperatureReceivedAtMs) > _config.temperatureMeasurementMaxAgeMs)) {
        _safetyReason = HeatingSafetyReason::BEER_MEASUREMENT_STALE;
        stopHeating(nowMs, "BEER_MEASUREMENT_STALE", true);
        return;
    }
    if (_beerMeasurement != TemperatureMeasurementState::VALID || !std::isfinite(_beerTemperatureC)) {
        _safetyReason = HeatingSafetyReason::BEER_MEASUREMENT_INVALID;
        stopHeating(nowMs, "BEER_MEASUREMENT_INVALID", true);
        return;
    }

    const float target = _controlState.targetTemperatureC;
    const float lower = target - _config.temperatureHysteresisC;

    // Safety and target reached always win over minimum switching times.
    if (_beerTemperatureC >= target) {
        stopHeating(nowMs, "TARGET_REACHED", false);
        _safetyReason = HeatingSafetyReason::NONE;
        return;
    }

    const unsigned long minimumOffMs = _config.minimumHeatingOffTimeSeconds * 1000UL;
    const unsigned long minimumOnMs = _config.minimumHeatingOnTimeSeconds * 1000UL;

    if (_heatingRequested) {
        // Stay on in the hysteresis band; minimum-on only limits later starts.
        if (nowMs - _lastHeatingOnMs >= minimumOnMs || _beerTemperatureC < lower) {
            applyHeating(true, nowMs, "AT_OR_BELOW_HEATING_THRESHOLD");
        } else {
            applyHeating(true, nowMs, "AT_OR_BELOW_HEATING_THRESHOLD");
        }
        _safetyReason = HeatingSafetyReason::NONE;
        return;
    }

    if (_beerTemperatureC <= lower && nowMs - _lastHeatingOffMs >= minimumOffMs) {
        applyHeating(true, nowMs, "AT_OR_BELOW_HEATING_THRESHOLD");
        _lastOffReason = nullptr;
    } else {
        stopHeating(nowMs, _beerTemperatureC <= lower ? "MINIMUM_OFF_TIME" : "WITHIN_HYSTERESIS", false);
    }
    _safetyReason = HeatingSafetyReason::NONE;
}
