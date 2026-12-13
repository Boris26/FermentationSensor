#include <Arduino.h>
#include <cmath>
#include "control/TemperatureController.h"

TemperatureController::TemperatureController(IHeatingActuator& actuator)
    : _actuator(actuator)
{
}

void TemperatureController::begin()
{
    _begun = true;
    _heatingRequested = false;
    _lastHeatingOffMs = millis();
    _actuator.setHeating(false);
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
        applyHeating(false, millis());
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
    _controlState = state;
    _hasControlState = true;
    _latestControlSequence = state.sequence;
    _hasControlSequence = true;
    return true;
}

void TemperatureController::clearControlState()
{
    _controlState = TemperatureControlState{};
    _hasControlState = false;
}

void TemperatureController::setBeerTemperature(float temperatureC, bool valid, unsigned long receivedAtMs)
{
    _hasBeerTemperature = true;
    _beerTemperatureC = temperatureC;
    _beerTemperatureValid = valid;
    _beerTemperatureReceivedAtMs = receivedAtMs;
}

void TemperatureController::applyHeating(bool enabled, unsigned long nowMs)
{
    if (enabled == _heatingRequested) return;
    _heatingRequested = enabled;
    if (enabled) _lastHeatingOnMs = nowMs;
    else _lastHeatingOffMs = nowMs;
    _actuator.setHeating(enabled);
}

void TemperatureController::update(unsigned long nowMs, bool measurementPaused, bool gatewayConnected)
{
    if (!_begun) {
        _safetyReason = HeatingSafetyReason::NOT_STARTED;
        applyHeating(false, nowMs);
        return;
    }

    if (!gatewayConnected) {
        setGatewaySession(_connectionGeneration, false);
        _safetyReason = HeatingSafetyReason::GATEWAY_DISCONNECTED;
        applyHeating(false, nowMs);
        return;
    }
    if (measurementPaused) {
        _safetyReason = HeatingSafetyReason::MEASUREMENT_PAUSED;
        applyHeating(false, nowMs);
        return;
    }
    if (!_hasControlState) {
        _safetyReason = HeatingSafetyReason::CONTROL_DISABLED;
        applyHeating(false, nowMs);
        return;
    }
    if (nowMs - _controlState.receivedAtMs > _config.temperatureControlStateMaxAgeMs) {
        _safetyReason = HeatingSafetyReason::CONTROL_STATE_STALE;
        applyHeating(false, nowMs);
        return;
    }
    if (!_controlState.controlEnabled) {
        _safetyReason = HeatingSafetyReason::CONTROL_DISABLED;
        applyHeating(false, nowMs);
        return;
    }
    if (!_controlState.targetTemperatureValid) {
        _safetyReason = HeatingSafetyReason::TARGET_MISSING;
        applyHeating(false, nowMs);
        return;
    }
    if (!std::isfinite(_controlState.targetTemperatureC) ||
        _controlState.targetTemperatureC < -50.0f || _controlState.targetTemperatureC > 100.0f) {
        _safetyReason = HeatingSafetyReason::TARGET_INVALID;
        applyHeating(false, nowMs);
        return;
    }
    if (!_hasBeerTemperature) {
        _safetyReason = HeatingSafetyReason::BEER_TEMPERATURE_MISSING;
        applyHeating(false, nowMs);
        return;
    }
    if (!_beerTemperatureValid || !std::isfinite(_beerTemperatureC)) {
        _safetyReason = HeatingSafetyReason::BEER_TEMPERATURE_INVALID;
        applyHeating(false, nowMs);
        return;
    }
    if (nowMs - _beerTemperatureReceivedAtMs > _config.temperatureMeasurementMaxAgeMs) {
        _safetyReason = HeatingSafetyReason::BEER_TEMPERATURE_STALE;
        applyHeating(false, nowMs);
        return;
    }

    const float target = _controlState.targetTemperatureC;
    const float lower = target - _config.temperatureHysteresisC;

    // Safety and target reached always win over minimum switching times.
    if (_beerTemperatureC >= target) {
        applyHeating(false, nowMs);
        _safetyReason = HeatingSafetyReason::NONE;
        return;
    }

    const unsigned long minimumOffMs = _config.minimumHeatingOffTimeSeconds * 1000UL;
    const unsigned long minimumOnMs = _config.minimumHeatingOnTimeSeconds * 1000UL;

    if (_heatingRequested) {
        // Stay on in the hysteresis band; minimum-on only limits later starts.
        if (nowMs - _lastHeatingOnMs >= minimumOnMs || _beerTemperatureC < lower) {
            applyHeating(true, nowMs);
        } else {
            applyHeating(true, nowMs);
        }
        _safetyReason = HeatingSafetyReason::NONE;
        return;
    }

    if (_beerTemperatureC <= lower && nowMs - _lastHeatingOffMs >= minimumOffMs) {
        applyHeating(true, nowMs);
    }
    _safetyReason = HeatingSafetyReason::NONE;
}
