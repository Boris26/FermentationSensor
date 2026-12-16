#include "sensors/TemperatureSensor.h"
#include <cstring>
#include <limits.h>
#include "config/Config.h"
#include "network/Log.h"

namespace {
constexpr uint32_t CONVERSION_MS = 750;
constexpr uint32_t BUSY_CHECK_INTERVAL_MS = 2;
constexpr uint32_t BUSY_CHECK_WINDOW_MS = 100;
constexpr uint8_t MAX_BUSY_CHECKS = 4;
constexpr uint32_t CONVERSION_GUARD_MS = 2 * CONVERSION_MS + 100;
constexpr uint32_t REACHABILITY_CHECK_INTERVAL_MS = 5000;
constexpr uint32_t MISSING_ASSIGNMENT_SCAN_INTERVAL_MS = 60000;
constexpr uint8_t FAILURES_BEFORE_PROBE = 2;
constexpr uint8_t PROBE_FAILURES_BEFORE_DISCONNECT = 2;
constexpr const char* STALE_ERROR = "TEMPERATURE_MEASUREMENT_STALE";

const char* roleName(uint8_t role) { return role == 0 ? "AMBIENT" : "BEER"; }

void incrementFailure(uint32_t& counter)
{
    if (counter != UINT32_MAX) ++counter;
}
}

TemperatureSensor::TemperatureSensor(uint8_t pin, TemperatureSensorStore& store)
    : _oneWire(pin), _sensorStore(store) {}

void TemperatureSensor::loadAssignments()
{
    TemperatureSensorId ids[2];
    bool configured[2] = {};
    _assignmentsReadable = _sensorStore.readAssignments(ids[0], configured[0], ids[1], configured[1]);
    const bool duplicate = configured[0] && configured[1] && ids[0].equals(ids[1]);
    for (uint8_t role = 0; role < 2; ++role) {
        auto& health = _health[role];
        auto& id = role == 0 ? _ambientSensorId : _beerSensorId;
        const char* error = !_assignmentsReadable ? "ASSIGNMENT_STORAGE_ERROR" :
            (duplicate ? "DUPLICATE_ROM_ASSIGNMENT" :
             (configured[role] && !ids[role].isValid() ? "INVALID_ROM_ASSIGNMENT" : nullptr));
        if (configured[role] != health.configured || !id.equals(ids[role]) || error != health.assignmentError)
            health = TemperatureSensorSnapshot{};
        id = ids[role];
        health.configured = configured[role];
        health.assignmentError = error;
        if (!health.configured && !error) health.connection = SensorConnectionState::NOT_CONFIGURED;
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
    LOG(DEBUG, "TemperatureSensor", "BUS_SCAN_STARTED");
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
    _hasBusScan = true;
    _busScanExpired = false;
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
        if (!health.configured || health.assignmentError) continue;
        for (uint8_t i = 0; i < _discoveredCount; ++i) {
            if (_discovered[i].equals(id)) {
                health.hasReachabilityCheck = true;
                health.lastReachabilityCheckMs = _lastBusScanMs;
                confirmReachability(role, _lastBusScanMs);
                break;
            }
        }
    }
    LOG(DEBUG, "TemperatureSensor", "BUS_SCAN_FINISHED devices=%u error=%s",
        unsigned(_discoveredCount), _discoveryError ? _discoveryError : "none");
}

bool TemperatureSensor::findAssignedRom(const TemperatureSensorId& id)
{
    if (!_oneWire.reset()) return false;
    _oneWire.write(0xF0); // Search ROM, following only the configured address.
    for (uint8_t bit = 0; bit < TemperatureSensorId::SIZE * 8; ++bit) {
        const bool expected = (id.bytes[bit / 8] >> (bit % 8)) & 1;
        const bool actual = _oneWire.read_bit();
        const bool complement = _oneWire.read_bit();
        if (expected ? complement : actual) return false;
        _oneWire.write_bit(expected);
    }
    return _oneWire.reset() != 0;
}

void TemperatureSensor::confirmReachability(uint8_t role, uint32_t now)
{
    auto& health = _health[role];
    const bool reconnected = health.connection == SensorConnectionState::DISCONNECTED;
    if (reconnected) {
        LOG(INFO, "TemperatureSensor", "SENSOR_RECONNECTED role=%s", roleName(role));
        if (!_conversionInProgress) _immediateMeasurementRequested = true;
    } else if (!health.hasConfirmedReachability) {
        LOG(INFO, "TemperatureSensor", "SENSOR_DETECTED role=%s", roleName(role));
    }
    health.connection = SensorConnectionState::CONNECTED;
    health.hasConfirmedReachability = true;
    health.reachabilityConfirmed = true;
    health.lastConfirmedReachabilityMs = now;
    health.consecutiveReachabilityFailures = 0;
}

bool TemperatureSensor::probeReachability(uint32_t now)
{
    for (uint8_t role = 0; role < 2; ++role) {
        auto& health = _health[role];
        if (!health.configured || health.assignmentError) continue;
        const bool needsProbe = health.consecutiveFailures >= FAILURES_BEFORE_PROBE ||
            health.connection == SensorConnectionState::DISCONNECTED;
        if (!needsProbe || (health.hasReachabilityCheck &&
            now - health.lastReachabilityCheckMs < REACHABILITY_CHECK_INTERVAL_MS)) continue;

        const auto& id = role == 0 ? _ambientSensorId : _beerSensorId;
        const bool found = findAssignedRom(id);
        const uint32_t checkedAt = millis();
        health.hasReachabilityCheck = true;
        health.lastReachabilityCheckMs = checkedAt;
        LOG(DEBUG, "TemperatureSensor", "ROM_PROBE role=%s found=%u", roleName(role), unsigned(found));
        if (found) {
            confirmReachability(role, checkedAt);
        } else {
            health.reachabilityConfirmed = false;
            incrementFailure(health.consecutiveReachabilityFailures);
            incrementFailure(health.totalReachabilityFailures);
            if (health.consecutiveReachabilityFailures >= PROBE_FAILURES_BEFORE_DISCONNECT &&
                health.connection != SensorConnectionState::DISCONNECTED) {
                health.connection = SensorConnectionState::DISCONNECTED;
                LOG(WARN, "TemperatureSensor", "SENSOR_UNREACHABLE role=%s misses=%lu", roleName(role),
                    static_cast<unsigned long>(health.consecutiveReachabilityFailures));
            }
        }
        return true;
    }
    return false;
}

bool TemperatureSensor::update(bool onDemandRequested)
{
    const uint32_t now = millis();
    expireHealth(now);
    if (_discovering) { discoveryStep(); return false; }
    if (!_conversionInProgress) {
        if (probeReachability(now)) return false;
        const uint32_t elapsed = now - _lastMeasurementMs;
        const bool automatic = _sessionMeasurementState == SessionMeasurementState::START_PENDING ||
            _immediateMeasurementRequested || elapsed >= _measurementIntervalMs;
        if (!automatic && (!onDemandRequested || _measurementIntervalMs - elapsed < CONVERSION_GUARD_MS)) return false;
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
    using State = TemperatureMeasurementState;
    auto& health = _health[_role];
    health.hasAttempted = true;
    health.lastAttemptMs = millis();
    const auto& id = _role == 0 ? _ambientSensorId : _beerSensorId;
    if (health.assignmentError) { recordRole(State::UNKNOWN, health.assignmentError); return; }
    if (!health.configured) { recordRole(State::UNKNOWN, "SENSOR_NOT_CONFIGURED"); return; }
    if (!_oneWire.reset()) { recordRole(State::CONVERSION_ERROR, "SENSOR_NOT_FOUND"); return; }
    _oneWire.select(id.bytes);
    _oneWire.write(0xB4); // Requires separate power; low can also indicate a bus fault.
    if (!_oneWire.read_bit()) { recordRole(State::CONVERSION_ERROR, "PARASITE_POWER_OR_BUS_LOW"); return; }
    if (!_oneWire.reset()) { recordRole(State::CONVERSION_ERROR, "CONVERSION_RESET_FAILED"); return; }
    _oneWire.select(id.bytes);
    _oneWire.write(0x44);
    _conversionStartedMs = millis();
    _busyChecks = 0;
    _rolePhase = RolePhase::WaitingForBusy;
    checkRoleBusy(_conversionStartedMs);
    LOG(DEBUG, "TemperatureSensor", "CONVERSION_STARTED role=%s", roleName(_role));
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

    LOG(DEBUG, "TemperatureSensor", "CONVERSION_BUSY_CHECK role=%s high_slots=%u elapsed_ms=%lu",
        roleName(_role), unsigned(_busyChecks), static_cast<unsigned long>(now - _conversionStartedMs));
    recordRole(TemperatureMeasurementState::CONVERSION_ERROR, "CONVERSION_BUSY_NOT_OBSERVED");
    // The sensor could still be converting even though no busy bit was seen.
    // Fail the reading now, but keep the bus reserved for the full dwell time.
    _rolePhase = RolePhase::HoldingBus;
}

void TemperatureSensor::finishRole()
{
    using State = TemperatureMeasurementState;
    if (!_oneWire.read_bit()) { recordRole(State::CONVERSION_ERROR, "CONVERSION_TIMEOUT"); return; }
    if (!_oneWire.reset()) { recordRole(State::CONVERSION_ERROR, "SENSOR_LOST_DURING_CONVERSION"); return; }
    const auto& id = _role == 0 ? _ambientSensorId : _beerSensorId;
    _oneWire.select(id.bytes);
    _oneWire.write(0xBE);
    uint8_t scratch[9];
    uint8_t any = 0;
    uint8_t all = 0xFF;
    for (auto& byte : scratch) {
        byte = _oneWire.read();
        any |= byte;
        all &= byte;
    }
    const bool presence = _oneWire.reset() != 0;
    if (!presence) { recordRole(State::READ_ERROR, "SENSOR_LOST_DURING_READ"); return; }
    if (all == 0xFF) { recordRole(State::READ_ERROR, "SCRATCHPAD_NO_RESPONSE"); return; }
    if (!any || OneWire::crc8(scratch, 8) != scratch[8]) { recordRole(State::CRC_ERROR, "SCRATCHPAD_CRC_ERROR"); return; }
    confirmReachability(_role, millis());
    // Match the installed DallasTemperature reset/underpower sentinels. An
    // ordinary 85 C result without the POR marker remains a legitimate value.
    if (scratch[0] == 0x50 && scratch[1] == 0x05 && scratch[6] == 0x0C) {
        recordRole(State::INVALID_VALUE, "POWER_ON_RESET"); return;
    }
    if (scratch[0] == 0xFF && scratch[1] == 0x07) { recordRole(State::INVALID_VALUE, "INSUFFICIENT_POWER"); return; }
    int16_t raw = int16_t((uint16_t(scratch[1]) << 8) | scratch[0]);
    const uint8_t resolution = (scratch[4] >> 5) & 3;
    raw &= int16_t(~((1 << (3 - resolution)) - 1));
    const float value = float(raw) / 16.0f;
    if (value < -55.0f || value > 125.0f) { recordRole(State::INVALID_VALUE, "TEMPERATURE_OUT_OF_RANGE"); return; }
    recordRole(State::VALID, nullptr, value);
}

void TemperatureSensor::recordRole(TemperatureMeasurementState state, const char* error, float value)
{
    const uint32_t now = millis();
    auto& reading = _cycleReadings[_role];
    reading = {value, !error, now, error};
    // Discarded success cannot restore or publish a live reading. A failure
    // still invalidates it immediately for control.
    if (_discardConversion && !error) return;

    auto& health = _health[_role];
    const bool errorChanged = error && (!health.lastError || std::strcmp(health.lastError, error) != 0);
    if (error) {
        if (state == TemperatureMeasurementState::CONVERSION_ERROR ||
            state == TemperatureMeasurementState::READ_ERROR || state == TemperatureMeasurementState::CRC_ERROR)
            health.reachabilityConfirmed = false;
        if (errorChanged) {
            LOG(WARN, "TemperatureSensor", "TEMPERATURE_MEASUREMENT_FAILED role=%s error=%s", roleName(_role), error);
        }
        health.historicalLastError = error;
        health.lastFailureMs = now;
        incrementFailure(health.totalFailures);
        incrementFailure(health.consecutiveFailures);
    } else {
        if (health.lastError) LOG(INFO, "TemperatureSensor", "TEMPERATURE_MEASUREMENT_RESTORED role=%s", roleName(_role));
        health.consecutiveFailures = 0;
        health.lastValid = reading;
    }
    health.measurement = state;
    health.lastError = error;
}

bool TemperatureSensor::finishCycle()
{
    _conversionInProgress = false;
    if (_discardConversion) { _discardConversion = false; return false; }
    const uint32_t now = millis();
    for (auto& reading : _cycleReadings) {
        if (reading.valid && now - reading.atMs > _measurementMaxAgeMs)
            reading = {DEVICE_DISCONNECTED_C, false, reading.atMs, STALE_ERROR};
    }
    ++_completed.sequence;
    _completed.onDemand = _conversionOnDemand;
    _completed.session = _conversionSessionMeasurement;
    _completed.ambient = _cycleReadings[0];
    _completed.beer = _cycleReadings[1];
    const bool valid = _completed.ambient.valid && _completed.beer.valid;
    _measurementAttempted = true;
    if (_conversionSessionMeasurement && _sessionMeasurementState == SessionMeasurementState::WAITING_RESULT && valid)
        _sessionMeasurementState = SessionMeasurementState::READY;
    return valid;
}

uint32_t TemperatureSensor::measurementMaxAgeMs() const
{
    // Allow a full acquisition interval plus the two conversions and bus/loop
    // handling. The shadow controller separately enforces its configured limit.
    const uint32_t minimumAgeMs = _measurementIntervalMs + CONVERSION_GUARD_MS + REACHABILITY_CHECK_INTERVAL_MS;
    return _measurementMaxAgeMs < minimumAgeMs ? minimumAgeMs : _measurementMaxAgeMs;
}

uint32_t TemperatureSensor::reachabilityMaxAgeMs() const
{
    return 2U * _measurementIntervalMs + REACHABILITY_CHECK_INTERVAL_MS;
}

bool TemperatureSensor::connectionExpired(const TemperatureSensorSnapshot& health, uint32_t now) const
{
    return health.connection == SensorConnectionState::CONNECTED &&
        now - health.lastConfirmedReachabilityMs > reachabilityMaxAgeMs();
}

bool TemperatureSensor::measurementExpired(const TemperatureSensorSnapshot& health, uint32_t now) const
{
    return health.hasCurrentMeasurement() && now - health.lastValid.atMs > measurementMaxAgeMs();
}

void TemperatureSensor::expireHealth(uint32_t now)
{
    if (_hasBusScan && now - _lastBusScanMs > reachabilityMaxAgeMs()) _busScanExpired = true;
    for (uint8_t role = 0; role < 2; ++role) {
        auto& health = _health[role];
        if (connectionExpired(health, now)) {
            health.connection = SensorConnectionState::UNKNOWN;
            health.reachabilityConfirmed = false;
            LOG(DEBUG, "TemperatureSensor", "REACHABILITY_CONFIRMATION_EXPIRED role=%s", roleName(role));
        }
        if (measurementExpired(health, now)) {
            health.measurement = TemperatureMeasurementState::STALE;
            health.lastError = STALE_ERROR;
            LOG(WARN, "TemperatureSensor", "TEMPERATURE_MEASUREMENT_STALE role=%s age_ms=%lu", roleName(role),
                static_cast<unsigned long>(now - health.lastValid.atMs));
        }
    }
}

TemperatureSensorSnapshot TemperatureSensor::snapshot(uint8_t role) const
{
    auto health = _health[role];
    const uint32_t now = millis();
    if (connectionExpired(health, now)) health.connection = SensorConnectionState::UNKNOWN;
    if (measurementExpired(health, now)) {
        health.measurement = TemperatureMeasurementState::STALE;
        health.lastError = STALE_ERROR;
    }
    return health;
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
    const bool missingAssignment = (!_health[0].configured && !_health[0].assignmentError) ||
        (!_health[1].configured && !_health[1].assignmentError);
    if (missingAssignment && (!_hasBusScan || uint32_t(millis() - _lastBusScanMs) >= MISSING_ASSIGNMENT_SCAN_INTERVAL_MS))
        startDiscovery();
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
    _health[0] = TemperatureSensorSnapshot{};
    _health[1] = TemperatureSensorSnapshot{};
    _measurementAttempted = false;
    _discoveredCount = 0;
    _hasBusScan = false;
    loadAssignments();
    startDiscovery();
    _immediateMeasurementRequested = true;
    return ambient && beer;
}
bool TemperatureSensor::areAllSensorsConnected() const { return isAmbientSensorConnected() && isBeerSensorConnected(); }
bool TemperatureSensor::isConversionInProgress() const { return _conversionInProgress; }
float TemperatureSensor::getBeerTemperature() const { return getBeerSnapshot().currentTemperature(); }
float TemperatureSensor::getAmbientTemperature() const { return getAmbientSnapshot().currentTemperature(); }
bool TemperatureSensor::isBusScanFresh() const
{
    return _hasBusScan && !_busScanExpired && uint32_t(millis() - _lastBusScanMs) <= reachabilityMaxAgeMs();
}
int TemperatureSensor::getDetectedDeviceCount() const { return _discoveredCount; }
bool TemperatureSensor::getDetectedAddress(int index, DeviceAddress& address) const
{
    if (index < 0 || index >= _discoveredCount) return false;
    memcpy(address, _discovered[index].bytes, sizeof(DeviceAddress));
    return true;
}
bool TemperatureSensor::isAmbientSensorConnected() const
{
    return getAmbientSnapshot().connection == SensorConnectionState::CONNECTED;
}
bool TemperatureSensor::isBeerSensorConnected() const
{
    return getBeerSnapshot().connection == SensorConnectionState::CONNECTED;
}
