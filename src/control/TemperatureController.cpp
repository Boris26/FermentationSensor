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
    _begun = true;
    _heatingRequested = false;
    _lastHeatingOffMs = millis();
    _actuator.setHeating(false);
    LOG(INFO, "TemperatureController", "TEMPERATURE_CONTROLLER_INITIALIZED heating_requested=false reason=waiting_for_control_state");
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
            stopHeating(now, registered ? "gateway_session_changed" : "gateway_disconnected", true);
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
    if (enabledChanged || targetChanged) {
        LOG(INFO, "TemperatureController", "CONTROL_STATE_ACCEPTED sequence=%lu enabled=%s",
            static_cast<unsigned long>(state.sequence), state.controlEnabled ? "true" : "false");
    }
    if (enabledChanged) {
        LOG(INFO, "TemperatureController", state.controlEnabled ? "CONTROL_ENABLED" : "CONTROL_DISABLED");
    }
    if (targetChanged) {
        if (state.targetTemperatureValid) {
            LOG(INFO, "TemperatureController", "TARGET_TEMPERATURE_CHANGED target_c=%.2f", state.targetTemperatureC);
        } else {
            LOG(INFO, "TemperatureController", "TARGET_TEMPERATURE_CHANGED target_c=missing");
        }
    }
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

void TemperatureController::applyHeating(bool enabled, unsigned long nowMs, const char* reason)
{
    if (enabled == _heatingRequested) return;
    _heatingRequested = enabled;
    if (enabled) _lastHeatingOnMs = nowMs;
    else _lastHeatingOffMs = nowMs;
    _actuator.setHeating(enabled);
    LOG(INFO, "TemperatureController", "HEATING_REQUEST_CHANGED enabled=%s reason=%s",
        enabled ? "true" : "false", reason);
}

void TemperatureController::stopHeating(unsigned long nowMs, const char* reason, bool safety)
{
    applyHeating(false, nowMs, reason);
    if (_lastOffReason == reason || (_lastOffReason && std::strcmp(_lastOffReason, reason) == 0)) return;
    _lastOffReason = reason;
    if (safety) {
        LOG(WARN, "TemperatureController", "HEATING_SAFETY_INHIBIT reason=%s", reason);
    } else {
        LOG(INFO, "TemperatureController", "HEATING_INHIBITED reason=%s", reason);
    }
}

void TemperatureController::update(unsigned long nowMs, bool measurementPaused, bool gatewayConnected)
{
    if (!_begun) {
        _safetyReason = HeatingSafetyReason::NOT_STARTED;
        stopHeating(nowMs, "not_started", false);
        return;
    }

    if (!gatewayConnected) {
        setGatewaySession(_connectionGeneration, false);
        _safetyReason = HeatingSafetyReason::GATEWAY_DISCONNECTED;
        stopHeating(nowMs, "gateway_disconnected", true);
        return;
    }
    if (measurementPaused) {
        _safetyReason = HeatingSafetyReason::MEASUREMENT_PAUSED;
        stopHeating(nowMs, "measurement_paused", false);
        return;
    }
    if (!_hasControlState) {
        _safetyReason = HeatingSafetyReason::CONTROL_DISABLED;
        stopHeating(nowMs, "waiting_for_control_state", false);
        return;
    }
    if (nowMs - _controlState.receivedAtMs > _config.temperatureControlStateMaxAgeMs) {
        _safetyReason = HeatingSafetyReason::CONTROL_STATE_STALE;
        stopHeating(nowMs, "control_state_stale", true);
        return;
    }
    if (!_controlState.controlEnabled) {
        _safetyReason = HeatingSafetyReason::CONTROL_DISABLED;
        stopHeating(nowMs, "control_disabled", false);
        return;
    }
    if (!_controlState.targetTemperatureValid) {
        _safetyReason = HeatingSafetyReason::TARGET_MISSING;
        stopHeating(nowMs, "target_missing", true);
        return;
    }
    if (!std::isfinite(_controlState.targetTemperatureC) ||
        _controlState.targetTemperatureC < -50.0f || _controlState.targetTemperatureC > 100.0f) {
        _safetyReason = HeatingSafetyReason::TARGET_INVALID;
        stopHeating(nowMs, "target_invalid", true);
        return;
    }
    if (!_hasBeerTemperature) {
        _safetyReason = HeatingSafetyReason::BEER_TEMPERATURE_MISSING;
        stopHeating(nowMs, "beer_temperature_missing", true);
        return;
    }
    if (!_beerTemperatureValid || !std::isfinite(_beerTemperatureC)) {
        _safetyReason = HeatingSafetyReason::BEER_TEMPERATURE_INVALID;
        stopHeating(nowMs, "beer_temperature_invalid", true);
        return;
    }
    if (nowMs - _beerTemperatureReceivedAtMs > _config.temperatureMeasurementMaxAgeMs) {
        _safetyReason = HeatingSafetyReason::BEER_TEMPERATURE_STALE;
        stopHeating(nowMs, "beer_temperature_stale", true);
        return;
    }

    const float target = _controlState.targetTemperatureC;
    const float lower = target - _config.temperatureHysteresisC;

    // Safety and target reached always win over minimum switching times.
    if (_beerTemperatureC >= target) {
        stopHeating(nowMs, "target_reached", false);
        _safetyReason = HeatingSafetyReason::NONE;
        return;
    }

    const unsigned long minimumOffMs = _config.minimumHeatingOffTimeSeconds * 1000UL;
    const unsigned long minimumOnMs = _config.minimumHeatingOnTimeSeconds * 1000UL;

    if (_heatingRequested) {
        // Stay on in the hysteresis band; minimum-on only limits later starts.
        if (nowMs - _lastHeatingOnMs >= minimumOnMs || _beerTemperatureC < lower) {
            applyHeating(true, nowMs, "below_hysteresis_threshold");
        } else {
            applyHeating(true, nowMs, "below_hysteresis_threshold");
        }
        _safetyReason = HeatingSafetyReason::NONE;
        return;
    }

    if (_beerTemperatureC <= lower && nowMs - _lastHeatingOffMs >= minimumOffMs) {
        applyHeating(true, nowMs, "below_hysteresis_threshold");
        _lastOffReason = nullptr;
    } else {
        stopHeating(nowMs, _beerTemperatureC <= lower ? "minimum_off_time" : "within_hysteresis", false);
    }
    _safetyReason = HeatingSafetyReason::NONE;
}
