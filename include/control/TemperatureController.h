#pragma once

#include <stdint.h>
#include "control/IHeatingActuator.h"
#include "control/TemperatureControlState.h"
#include "config/SensorConfig.h"
#include "sensors/TemperatureSnapshot.h"

enum class HeatingSafetyReason {
    NONE,
    NOT_STARTED,
    CONTROL_DISABLED,
    TARGET_MISSING,
    TARGET_INVALID,
    BEER_TEMPERATURE_MISSING,
    BEER_MEASUREMENT_INVALID,
    BEER_MEASUREMENT_STALE,
    BEER_SENSOR_DISCONNECTED,
    BEER_SENSOR_NOT_CONFIGURED,
    CONTROL_STATE_STALE,
    GATEWAY_DISCONNECTED,
    MEASUREMENT_PAUSED,
    INTERNAL_ERROR
};

class TemperatureController {
public:
    TemperatureController(IHeatingActuator& actuator);

    void begin();
    void applyConfig(const SensorConfig& config);
    void setGatewaySession(uint32_t generation, bool registered);
    bool setControlState(const TemperatureControlState& state);
    void clearControlState();
    void setBeerTemperature(float temperatureC, bool valid, unsigned long receivedAtMs);
    void setBeerTemperature(const TemperatureSensorSnapshot& sensor);
    void update(unsigned long nowMs, bool measurementPaused, bool gatewayConnected);

    bool isHeatingRequested() const { return _heatingRequested; }
    HeatingSafetyReason getSafetyReason() const { return _safetyReason; }

private:
    IHeatingActuator& _actuator;
    SensorConfig _config = SensorConfig::defaults();
    TemperatureControlState _controlState;
    bool _hasControlState = false;
    uint32_t _connectionGeneration = 0;
    bool _gatewaySessionKnown = false;
    bool _gatewayRegistered = false;
    uint32_t _latestControlSequence = 0;
    bool _hasControlSequence = false;
    float _beerTemperatureC = 0.0f;
    bool _hasBeerTemperature = false;
    SensorConnectionState _beerConnection = SensorConnectionState::UNKNOWN;
    TemperatureMeasurementState _beerMeasurement = TemperatureMeasurementState::UNKNOWN;
    uint32_t _beerTemperatureReceivedAtMs = 0;
    bool _begun = false;
    bool _heatingRequested = false;
    HeatingSafetyReason _safetyReason = HeatingSafetyReason::NOT_STARTED;
    unsigned long _lastHeatingOnMs = 0;
    unsigned long _lastHeatingOffMs = 0;

    const char* _lastOffReason = nullptr;

    void logDecision(LogLevel level, const char* event, const char* reason) const;
    void applyHeating(bool enabled, unsigned long nowMs, const char* reason);
    void stopHeating(unsigned long nowMs, const char* reason, bool safety);
};
