#include "sensors/TemperatureSensor.h"
#include <cstring>
#include <limits.h>
#include "config/Config.h"

namespace {
constexpr uint32_t CONVERSION_MS = 750;
constexpr uint32_t BUSY_CHECK_INTERVAL_MS = 2;
constexpr uint32_t BUSY_CHECK_WINDOW_MS = 100;
constexpr uint8_t MAX_BUSY_CHECKS = 4;
constexpr uint32_t CONVERSION_GUARD_MS = 2 * CONVERSION_MS + 100;
}

TemperatureSensor::TemperatureSensor(uint8_t pin, TemperatureSensorStore& store)
    : _oneWire(pin), _sensorStore(store) {}

void TemperatureSensor::loadAssignments()
{
    bool ambient = false, beer = false;
    _assignmentsReadable = _sensorStore.readAssignments(_ambientSensorId, ambient, _beerSensorId, beer);
    _health[0].configured = ambient;
    _health[1].configured = beer;
    for (uint8_t role = 0; role < 2; ++role) {
        const auto& id = role == 0 ? _ambientSensorId : _beerSensorId;
        _health[role].assignmentError = !_assignmentsReadable ? "ASSIGNMENT_STORAGE_ERROR" :
            (_health[role].configured && !id.isValid() ? "INVALID_ROM_ASSIGNMENT" : nullptr);
    }
    if (ambient && beer && _ambientSensorId.equals(_beerSensorId)) {
        _health[0].assignmentError = _health[1].assignmentError = "DUPLICATE_ROM_ASSIGNMENT";
    }
}

void TemperatureSensor::begin()
{
    loadAssignments();
    startDiscovery();
    _immediateMeasurementRequested = true;
}

void TemperatureSensor::startDiscovery()
{
    if (_conversionInProgress || _discovering) return;
    _oneWire.reset_search();
    _discoveryCount = 0;
    _searchAttempts = 0;
    _discoveryError = nullptr;
    _discovering = true;
}

void TemperatureSensor::discoveryStep()
{
    TemperatureSensorId id;
    ++_searchAttempts;
    if (!_oneWire.search(id.bytes)) {
        finishDiscovery();
        return;
    }
    if (id.isValid()) {
        if (_discoveryCount == MAX_DISCOVERED) {
            _discoveryError = "DISCOVERY_CAPACITY_EXCEEDED";
            finishDiscovery();
            return;
        }
        _discoveryWork[_discoveryCount++] = id;
    } else {
        // Never learn from a partial/invalid enumeration.
        _discoveryError = "INVALID_DISCOVERY_ROM";
    }
    if (_searchAttempts >= 16) {
        _discoveryError = "DISCOVERY_ATTEMPT_LIMIT";
        finishDiscovery();
    }
}

void TemperatureSensor::finishDiscovery()
{
    _discovering = false;
    _lastBusScanMs = millis();
    _discoveredCount = _discoveryCount;
    for (uint8_t i = 0; i < _discoveredCount; ++i) _discovered[i] = _discoveryWork[i];
    // Existing assignments (including malformed ones) never become learning candidates.
    if (_assignmentsReadable && !_discoveryError && !_health[0].assignmentError && !_health[1].assignmentError) {
        if (!_health[0].configured && !_health[1].configured && _discoveredCount == 1) {
            if (_sensorStore.saveAmbientSensor(_discovered[0])) loadAssignments();
            else _discoveryError = "ASSIGNMENT_SAVE_FAILED";
        }
        if (_health[0].configured && !_health[1].configured) {
            uint8_t unknown = 0;
            TemperatureSensorId candidate;
            for (uint8_t i = 0; i < _discoveredCount; ++i) {
                if (!_discovered[i].equals(_ambientSensorId)) { ++unknown; candidate = _discovered[i]; }
            }
            if (unknown == 1) {
                if (_sensorStore.saveBeerSensor(candidate)) loadAssignments();
                else _discoveryError = "ASSIGNMENT_SAVE_FAILED";
            }
        }
    }
    for (uint8_t role = 0; role < 2; ++role) {
        auto& health = _health[role];
        const auto& id = role == 0 ? _ambientSensorId : _beerSensorId;
        health.present = false;
        if (!health.configured || health.assignmentError) continue;
        for (uint8_t i = 0; i < _discoveredCount; ++i) {
            if (_discovered[i].equals(id)) {
                health.present = true;
                break;
            }
        }
    }
}

bool TemperatureSensor::update(bool onDemandRequested)
{
    const uint32_t now = millis();
    if (_discovering) { discoveryStep(); return false; }
    if (!_conversionInProgress) {
        const uint32_t elapsed = now - _lastMeasurementMs;
        const bool automatic = _sessionMeasurementState == SessionMeasurementState::START_PENDING ||
            _immediateMeasurementRequested || elapsed >= TEMPERATURE_INTERVAL_MS;
        if (!automatic && (!onDemandRequested || TEMPERATURE_INTERVAL_MS - elapsed < CONVERSION_GUARD_MS)) return false;
        _conversionOnDemand = !automatic;
        _conversionSessionMeasurement = automatic && _sessionMeasurementState != SessionMeasurementState::NONE;
        if (_conversionSessionMeasurement || _sessionMeasurementState == SessionMeasurementState::READY)
            _sessionMeasurementState = SessionMeasurementState::WAITING_RESULT;
        if (automatic) _lastMeasurementMs = now;
        _immediateMeasurementRequested = false;
        _conversionInProgress = true;
        _role = 0;
        _cycleReadings[0] = TemperatureReading{};
        _cycleReadings[1] = TemperatureReading{};
        startRole();
        return false;
    }
    if (_rolePhase == RolePhase::WaitingForBusy) checkRoleBusy(now);
    if (_rolePhase != RolePhase::Idle) {
        if (uint32_t(now - _conversionStartedMs) < CONVERSION_MS) return false;
        if (_rolePhase == RolePhase::WaitingForCompletion) finishRole();
        _rolePhase = RolePhase::Idle;
    }
    if (++_role < 2) { startRole(); return false; }
    return finishCycle();
}

void TemperatureSensor::startRole()
{
    auto& health = _health[_role];
    health.lastAttemptMs = millis();
    const auto& id = _role == 0 ? _ambientSensorId : _beerSensorId;
    if (health.assignmentError) { recordRole(health.assignmentError); return; }
    if (!health.configured) { recordRole("SENSOR_NOT_CONFIGURED"); return; }
    if (!_oneWire.reset()) { recordRole("SENSOR_NOT_FOUND"); return; }
    _oneWire.select(id.bytes);
    _oneWire.write(0xB4); // Requires separate power; low can also indicate a bus fault.
    if (!_oneWire.read_bit()) { recordRole("PARASITE_POWER_OR_BUS_LOW"); return; }
    if (!_oneWire.reset()) { recordRole("CONVERSION_RESET_FAILED"); return; }
    _oneWire.select(id.bytes);
    _oneWire.write(0x44);
    _conversionStartedMs = millis();
    _busyChecks = 0;
    _rolePhase = RolePhase::WaitingForBusy;
    checkRoleBusy(_conversionStartedMs);
}

void TemperatureSensor::checkRoleBusy(uint32_t now)
{
    // Only read slots may follow Convert T until the role releases the bus.
    if (uint32_t(now - _conversionStartedMs) < BUSY_CHECK_WINDOW_MS) {
        if (_busyChecks != 0 && uint32_t(now - _lastBusyCheckMs) < BUSY_CHECK_INTERVAL_MS) return;
        _lastBusyCheckMs = now;
        if (!_oneWire.read_bit()) {
            _rolePhase = RolePhase::WaitingForCompletion;
            return;
        }
        if (++_busyChecks < MAX_BUSY_CHECKS) return;
    }

    recordRole("CONVERSION_BUSY_NOT_OBSERVED");
    // The sensor could still be converting even though no busy bit was seen.
    // Fail the reading now, but keep the bus reserved for the full dwell time.
    _rolePhase = RolePhase::HoldingBus;
}

void TemperatureSensor::finishRole()
{
    if (!_oneWire.read_bit()) { recordRole("CONVERSION_TIMEOUT"); return; }
    if (!_oneWire.reset()) { recordRole("SENSOR_LOST_DURING_CONVERSION"); return; }
    const auto& id = _role == 0 ? _ambientSensorId : _beerSensorId;
    _oneWire.select(id.bytes);
    _oneWire.write(0xBE);
    uint8_t scratch[9];
    uint8_t any = 0;
    for (uint8_t i = 0; i < 9; ++i) { scratch[i] = _oneWire.read(); any |= scratch[i]; }
    const bool presence = _oneWire.reset() != 0;
    if (!presence) { recordRole("SENSOR_LOST_DURING_READ"); return; }
    if (!any || OneWire::crc8(scratch, 8) != scratch[8]) { recordRole("SCRATCHPAD_CRC_ERROR"); return; }
    _health[_role].present = true;
    // Match the installed DallasTemperature reset/underpower sentinels. An
    // ordinary 85 C result without the POR marker remains a legitimate value.
    if (scratch[0] == 0x50 && scratch[1] == 0x05 && scratch[6] == 0x0C) {
        recordRole("POWER_ON_RESET"); return;
    }
    if (scratch[0] == 0xFF && scratch[1] == 0x07) { recordRole("INSUFFICIENT_POWER"); return; }
    int16_t raw = int16_t((uint16_t(scratch[1]) << 8) | scratch[0]);
    const uint8_t resolution = (scratch[4] >> 5) & 3;
    raw &= int16_t(~((1 << (3 - resolution)) - 1));
    const float value = float(raw) / 16.0f;
    if (value < -55.0f || value > 125.0f) { recordRole("TEMPERATURE_OUT_OF_RANGE"); return; }
    recordRole(nullptr, value);
}

void TemperatureSensor::recordRole(const char* error, float value)
{
    auto& health = _health[_role];
    health.lastError = error;
    if (error) {
        health.historicalLastError = error;
        health.lastFailureMs = millis();
        if (health.totalFailures != UINT32_MAX) ++health.totalFailures;
        if (health.consecutiveFailures != UINT32_MAX) ++health.consecutiveFailures;
    } else {
        health.consecutiveFailures = 0;
        health.lastSuccessMs = millis();
    }
    auto& reading = _cycleReadings[_role];
    reading.valid = !error;
    reading.error = error;
    reading.atMs = millis();
    reading.celsius = value;
    // Cancellation suppresses publication, but an observed failure must still
    // invalidate heating immediately; it cannot preserve a stale valid sample.
    if (!_discardConversion || error) _readings[_role] = reading;
    _ambientMeasurementValid = _readings[0].valid;
    _beerMeasurementValid = _readings[1].valid;
    if (_readings[0].valid) _ambientTemperature = _readings[0].celsius;
    if (_readings[1].valid) { _beerTemperature = _readings[1].celsius; _beerMeasurementMs = _readings[1].atMs; }
    updateDiagnostic(_role, error);
}

bool TemperatureSensor::finishCycle()
{
    _conversionInProgress = false;
    if (_discardConversion) { _discardConversion = false; return false; }
    ++_completed.sequence;
    _completed.onDemand = _conversionOnDemand;
    _completed.session = _conversionSessionMeasurement;
    _completed.ambient = _cycleReadings[0];
    _completed.beer = _cycleReadings[1];
    const bool valid = _completed.ambient.valid && _completed.beer.valid;
    _measurementAttempted = true;
    _lastMeasurementValid = valid;
    if (_conversionSessionMeasurement && _sessionMeasurementState == SessionMeasurementState::WAITING_RESULT && valid)
        _sessionMeasurementState = SessionMeasurementState::READY;
    return valid;
}

void TemperatureSensor::updateDiagnostic(uint8_t role, const char* error)
{
    bool& initialized = role == 0 ? _ambientDiagnosticInitialized : _beerDiagnosticInitialized;
    bool& failed = role == 0 ? _ambientDiagnosticFailed : _beerDiagnosticFailed;
    bool& pending = role == 0 ? _ambientDiagnosticUpdatePending : _beerDiagnosticUpdatePending;
    const char*& previous = role == 0 ? _ambientDiagnosticError : _beerDiagnosticError;
    const bool changed = (previous == nullptr) != (error == nullptr) || (previous && error && strcmp(previous, error) != 0);
    if ((initialized && changed) || (!initialized && error)) pending = true;
    initialized = true;
    failed = error != nullptr;
    previous = error;
}

void TemperatureSensor::requestImmediateMeasurement()
{
    // onDemand remains the completed cycle's ownership flag until another
    // cycle starts. Consult it only while physical work is actually running.
    if (_conversionInProgress && !_conversionOnDemand) _discardConversion = true;
    _sessionMeasurementState = SessionMeasurementState::START_PENDING;
}
void TemperatureSensor::cancelImmediateMeasurementRequest()
{
    _sessionMeasurementState = SessionMeasurementState::NONE;
    _discardConversion = _conversionInProgress && _conversionSessionMeasurement;
}
bool TemperatureSensor::isSessionMeasurementReady() const { return _sessionMeasurementState == SessionMeasurementState::READY; }
void TemperatureSensor::acknowledgeSessionMeasurement() { _sessionMeasurementState = SessionMeasurementState::NONE; }
void TemperatureSensor::refresh()
{
    if (_conversionInProgress || _discovering) return;
    if (!_assignmentsReadable) loadAssignments();
    if (!_health[0].configured || !_health[1].configured) startDiscovery();
    _immediateMeasurementRequested = true;
}
bool TemperatureSensor::requestDiscovery()
{
    if (_conversionInProgress || _discovering) return false;
    startDiscovery();
    _immediateMeasurementRequested = true;
    return true;
}
bool TemperatureSensor::resetSensorAssignments()
{
    if (_conversionInProgress || _discovering) return false;
    const bool ambient = _sensorStore.clearAmbientSensor();
    const bool beer = _sensorStore.clearBeerSensor();
    // Even partial persistence failures must invalidate the old controller view.
    _readings[0] = TemperatureReading{}; _readings[1] = TemperatureReading{};
    _health[0].present = _health[1].present = false;
    _ambientMeasurementValid = _beerMeasurementValid = _lastMeasurementValid = false;
    loadAssignments();
    startDiscovery();
    _immediateMeasurementRequested = true;
    return ambient && beer;
}
bool TemperatureSensor::areAllSensorsConnected() { return _ambientMeasurementValid && _beerMeasurementValid; }
bool TemperatureSensor::isConversionInProgress() const { return _conversionInProgress; }
float TemperatureSensor::getBeerTemperature() const { return _beerTemperature; }
float TemperatureSensor::getAmbientTemperature() const { return _ambientTemperature; }
int TemperatureSensor::getDetectedDeviceCount() const { return _discoveredCount; }
bool TemperatureSensor::getDetectedAddress(int index, DeviceAddress& address) const
{
    if (index < 0 || index >= _discoveredCount) return false;
    memcpy(address, _discovered[index].bytes, sizeof(DeviceAddress));
    return true;
}
bool TemperatureSensor::isAmbientSensorConnected() const { return _health[0].present; }
bool TemperatureSensor::isBeerSensorConnected() const { return _health[1].present; }
