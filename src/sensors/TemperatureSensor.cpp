#include "sensors/TemperatureSensor.h"
#include <math.h>
#include "config/Config.h"

namespace
{
constexpr unsigned long MAX_CONVERSION_TIME_MS = 750;
constexpr unsigned long AUTOMATIC_CONVERSION_GUARD_MS = MAX_CONVERSION_TIME_MS + 50;
}

TemperatureSensor::TemperatureSensor(
    uint8_t pin,
    TemperatureSensorStore& sensorStore
)
    : _pin(pin),
      _oneWire(pin),
      _sensors(&_oneWire),
      _sensorStore(sensorStore)
{
}

void TemperatureSensor::begin()
{
    _sensors.begin();
    _sensors.setWaitForConversion(false);
    _lastBusScanMs = millis();

    const int sensorCount =
        _sensors.getDeviceCount();

    Serial.print("DS18B20 sensors found: ");
    Serial.println(sensorCount);

    if (_sensorStore.hasAmbientSensor()) {
        _ambientSensorId = _sensorStore.loadAmbientSensor();

        Serial.print("Stored ambient sensor: ");

        DeviceAddress address;
        for (uint8_t i = 0; i < 8; ++i) address[i] = _ambientSensorId.bytes[i];
        printSensorAddress(address);
        Serial.println();
    }

    if (_sensorStore.hasBeerSensor()) {
        _beerSensorId = _sensorStore.loadBeerSensor();

        Serial.print("Stored beer sensor: ");

        DeviceAddress address;
        for (uint8_t i = 0; i < 8; ++i) address[i] = _beerSensorId.bytes[i];
        printSensorAddress(address);
        Serial.println();
    }

    for (int i = 0; i < sensorCount; ++i) {
        DeviceAddress address;
        if (!_sensors.getAddress(address, i)) continue;

        Serial.print("Sensor ");
        Serial.print(i);
        Serial.print(" address: ");
        printSensorAddress(address);
        Serial.println();
    }

    // Learning is intentionally conservative: exactly one connected sensor is
    // Ambient until an existing Ambient is known. Only exactly one unknown
    // sensor is assigned as Beer. Address order is never used for assignment.
    if (!_ambientSensorId.isValid() && sensorCount == 1) {
        DeviceAddress address;
        if (_sensors.getAddress(address, 0)) {
            const TemperatureSensorId sensorId = toSensorId(address);
            if (_sensorStore.saveAmbientSensor(sensorId)) {
                _ambientSensorId = sensorId;
                Serial.print("Ambient sensor learned: ");
                printSensorAddress(address);
                Serial.println();
            }
        }
    }

    if (_ambientSensorId.isValid()) {
        int unknownCount = 0;
        TemperatureSensorId unknownSensorId;
        DeviceAddress unknownAddress;

        for (int i = 0; i < sensorCount; ++i) {
            DeviceAddress address;
            if (!_sensors.getAddress(address, i)) continue;

            const TemperatureSensorId sensorId = toSensorId(address);
            if (sensorId.equals(_ambientSensorId)) continue;

            ++unknownCount;
            unknownSensorId = sensorId;
            for (uint8_t j = 0; j < 8; ++j) unknownAddress[j] = address[j];
        }

        if (unknownCount == 1 && !_beerSensorId.isValid()) {
            if (_sensorStore.saveBeerSensor(unknownSensorId)) {
                _beerSensorId = unknownSensorId;
                Serial.print("Beer sensor learned: ");
                printSensorAddress(unknownAddress);
                Serial.println();
            }
        } else if (unknownCount > 1) {
            Serial.println("Multiple unknown temperature sensors found.");
        }
    }

    if (_ambientSensorId.isValid()) {
        Serial.print("Ambient sensor: ");
        Serial.println(isSensorConnected(_ambientSensorId) ? "connected" : "disconnected");
    }

    if (_beerSensorId.isValid()) {
        Serial.print("Beer sensor: ");
        Serial.println(isSensorConnected(_beerSensorId) ? "connected" : "disconnected");
    }

    _ambientMeasurementValid = false;
    _beerMeasurementValid = false;
    _ambientDiagnosticInitialized = false;
    _beerDiagnosticInitialized = false;
    _ambientDiagnosticFailed = false;
    _beerDiagnosticFailed = false;
    _ambientDiagnosticError = nullptr;
    _beerDiagnosticError = nullptr;
    _ambientDiagnosticUpdatePending = false;
    _beerDiagnosticUpdatePending = false;
    _measurementAttempted = false;
    _lastMeasurementValid = false;
    if (_sessionMeasurementState == SessionMeasurementState::READY)
        _sessionMeasurementState = SessionMeasurementState::WAITING_RESULT;
    _immediateMeasurementRequested = true;
}

bool TemperatureSensor::update(bool onDemandRequested)
{
    const unsigned long now =
        millis();

    if (!_conversionInProgress) {
        const unsigned long elapsedMs = now - _lastMeasurementMs;
        const bool automaticDue =
            _sessionMeasurementState == SessionMeasurementState::START_PENDING ||
            _immediateMeasurementRequested || elapsedMs >= TEMPERATURE_INTERVAL_MS;

        if (!automaticDue) {
            if (!onDemandRequested) return false;
            // Leave room for an immediately upcoming automatic measurement.
            // Subtraction is safe here because elapsedMs is below the interval.
            if (TEMPERATURE_INTERVAL_MS - elapsedMs < AUTOMATIC_CONVERSION_GUARD_MS) return false;
        }

        _conversionOnDemand = !automaticDue;
        _conversionSessionMeasurement = automaticDue &&
            _sessionMeasurementState != SessionMeasurementState::NONE;
        if (_conversionSessionMeasurement || _sessionMeasurementState == SessionMeasurementState::READY)
            _sessionMeasurementState = SessionMeasurementState::WAITING_RESULT;
        if (automaticDue) _lastMeasurementMs = now;
        _conversionTimeMs = getConversionTimeMs();
        _conversionInProgress = true;
        _immediateMeasurementRequested = false;

        _sensors.requestTemperatures();
        _conversionStartedMs = millis();
        return false;
    }

    if (
        now - _conversionStartedMs <
        _conversionTimeMs
    ) {
        return false;
    }

    _conversionInProgress = false;
    if (_discardConversion) {
        _discardConversion = false;
        return false;
    }

    const int sensorCount =
        _sensors.getDeviceCount();


    bool ambientMeasurementReceived =
        false;

    bool beerMeasurementReceived =
        false;

    bool ambientSensorFound =
        false;

    bool beerSensorFound =
        false;


    _ambientMeasurementValid = false;
    _beerMeasurementValid = false;


    for (int i = 0; i < sensorCount; ++i) {
        DeviceAddress address;


        if (!_sensors.getAddress(address, i)) {
            continue;
        }


        const float temperature =
            _sensors.getTempC(address);


        if (isAmbientSensor(address)) {
            ambientSensorFound = true;
            if (temperature == DEVICE_DISCONNECTED_C || !isfinite(temperature)) {
                Serial.println("Ambient temperature sensor returned an invalid value.");
                continue;
            }

            _ambientTemperature = temperature;
            _ambientMeasurementValid = true;
            ambientMeasurementReceived = true;
        }
        else if (isBeerSensor(address)) {
            beerSensorFound = true;
            if (temperature == DEVICE_DISCONNECTED_C || !isfinite(temperature)) {
                Serial.println("Beer temperature sensor returned an invalid value.");
                continue;
            }

            _beerTemperature = temperature;
            _beerMeasurementValid = true;
            _beerMeasurementMs = millis();
            beerMeasurementReceived = true;
        }
        else {
            Serial.print("Unknown sensor ");
            printSensorAddress(address);
            Serial.println();
        }
    }

    updateTemperatureDiagnostic(
        _ambientSensorId.isValid(), ambientSensorFound,
        ambientMeasurementReceived,
        _ambientDiagnosticInitialized, _ambientDiagnosticFailed,
        _ambientDiagnosticError, _ambientDiagnosticUpdatePending
    );
    updateTemperatureDiagnostic(
        _beerSensorId.isValid(), beerSensorFound,
        beerMeasurementReceived,
        _beerDiagnosticInitialized, _beerDiagnosticFailed,
        _beerDiagnosticError, _beerDiagnosticUpdatePending
    );

    const bool valid = ambientMeasurementReceived && beerMeasurementReceived;
    if (!_conversionOnDemand) {
        _measurementAttempted = true;
        _lastMeasurementValid = valid;
    }
    if (_conversionSessionMeasurement &&
        _sessionMeasurementState == SessionMeasurementState::WAITING_RESULT && valid)
        _sessionMeasurementState = SessionMeasurementState::READY;

    return valid;
}

void TemperatureSensor::requestImmediateMeasurement()
{
    // A conversion which started before the session transition must not
    // provide its cached result as the session's initial measurement.
    // A separate on-demand conversion must not be discarded by session state.
    if (!_conversionOnDemand) {
        _discardConversion = _conversionInProgress;
    }
    _sessionMeasurementState = SessionMeasurementState::START_PENDING;
}

void TemperatureSensor::cancelImmediateMeasurementRequest()
{
    _sessionMeasurementState = SessionMeasurementState::NONE;
    // The physical bus remains busy until its normal deadline. Only a result
    // started for the cancelled session request is obsolete. A running regular
    // automatic/health conversion or independent on-demand reply remains usable.
    _discardConversion = _conversionInProgress && _conversionSessionMeasurement;
}

bool TemperatureSensor::isSessionMeasurementReady() const
{
    return _sessionMeasurementState == SessionMeasurementState::READY;
}

void TemperatureSensor::acknowledgeSessionMeasurement()
{
    _sessionMeasurementState = SessionMeasurementState::NONE;
}


unsigned long TemperatureSensor::getConversionTimeMs()
{
    uint8_t highestResolution = 9;

    const int sensorCount =
        _sensors.getDeviceCount();

    for (int index = 0; index < sensorCount; ++index) {
        DeviceAddress address;

        if (!_sensors.getAddress(address, index)) {
            continue;
        }

        const uint8_t resolution =
            _sensors.getResolution(address);

        if (resolution > highestResolution) {
            highestResolution = resolution;
        }
    }

    switch (highestResolution) {
        case 9:
            return 94;

        case 10:
            return 188;

        case 11:
            return 375;

        default:
            return MAX_CONVERSION_TIME_MS;
    }
}

bool TemperatureSensor::areAllSensorsConnected()
{
    // Once a real measurement has completed it is the cheapest and strongest
    // readiness signal: both configured sensors had to return valid values.
    // Avoid rediscovering the OneWire bus on every one-second readiness check.
    if (_measurementAttempted) {
        return _lastMeasurementValid;
    }

    // Solange noch kein Ambient-Sensor konfiguriert
    // wurde, ist die Sensorkonfiguration nicht vollständig.
    if (!_ambientSensorId.isValid()) {
        return false;
    }

    if (!_beerSensorId.isValid()) {
        return false;
    }

    if (!isSensorConnected(_ambientSensorId)) {
        return false;
    }

    if (!isSensorConnected(_beerSensorId)) {
        return false;
    }

    return true;
}

void TemperatureSensor::printSensorAddress(
    const DeviceAddress& address
)
{
    for (uint8_t i = 0; i < 8; ++i) {
        if (address[i] < 16) {
            Serial.print('0');
        }

        Serial.print(address[i], HEX);

        if (i < 7) {
            Serial.print(':');
        }
    }
}

TemperatureSensorId
TemperatureSensor::toSensorId(
    const DeviceAddress& address
) const
{
    TemperatureSensorId sensorId;

    for (uint8_t i = 0; i < 8; ++i) {
        sensorId.bytes[i] = address[i];
    }

    return sensorId;
}

bool TemperatureSensor::isAmbientSensor(
    const DeviceAddress& address
) const
{
    if (!_ambientSensorId.isValid()) return false;
    return _ambientSensorId.equals(toSensorId(address));
}

bool TemperatureSensor::isBeerSensor(
    const DeviceAddress& address
) const
{
    if (!_beerSensorId.isValid()) return false;
    return _beerSensorId.equals(toSensorId(address));
}

bool TemperatureSensor::isSensorConnected(
    const TemperatureSensorId& sensorId
) const
{
    if (!sensorId.isValid()) {
        return false;
    }

    const int sensorCount =
        _sensors.getDeviceCount();

    for (int i = 0; i < sensorCount; ++i) {
        DeviceAddress address;

        if (!_sensors.getAddress(address, i)) {
            continue;
        }

        const TemperatureSensorId currentSensorId =
            toSensorId(address);

        if (currentSensorId.equals(sensorId)) {
            return true;
        }
    }

    return false;
}

int TemperatureSensor::getDetectedDeviceCount() const
{
    return _sensors.getDeviceCount();
}

bool TemperatureSensor::getDetectedAddress(int index, DeviceAddress& address) const
{
    return _sensors.getAddress(address, index);
}

bool TemperatureSensor::isAmbientSensorConnected() const
{
    return isSensorConnected(_ambientSensorId);
}

bool TemperatureSensor::isBeerSensorConnected() const
{
    return isSensorConnected(_beerSensorId);
}

void TemperatureSensor::refresh()
{
    if (_conversionInProgress) return;

    _sensors.begin();
    _lastBusScanMs = millis();

    const int sensorCount = _sensors.getDeviceCount();

    if (!_ambientSensorId.isValid() && sensorCount == 1) {
        DeviceAddress address;
        if (_sensors.getAddress(address, 0)) {
            const TemperatureSensorId sensorId = toSensorId(address);
            if (_sensorStore.saveAmbientSensor(sensorId)) {
                _ambientSensorId = sensorId;
                Serial.print("Ambient sensor learned: ");
                printSensorAddress(address);
                Serial.println();
            }
        }
    }

    if (_ambientSensorId.isValid()) {
        int unknownCount = 0;
        TemperatureSensorId unknownSensorId;
        DeviceAddress unknownAddress;

        for (int i = 0; i < sensorCount; ++i) {
            DeviceAddress address;
            if (!_sensors.getAddress(address, i)) continue;

            const TemperatureSensorId sensorId = toSensorId(address);
            if (sensorId.equals(_ambientSensorId)) continue;

            ++unknownCount;
            unknownSensorId = sensorId;
            for (uint8_t j = 0; j < 8; ++j) unknownAddress[j] = address[j];
        }

        if (unknownCount == 1 && !_beerSensorId.isValid()) {
            if (_sensorStore.saveBeerSensor(unknownSensorId)) {
                _beerSensorId = unknownSensorId;
                Serial.print("Beer sensor learned: ");
                printSensorAddress(unknownAddress);
                Serial.println();
            }
        }
    }

    _measurementAttempted = false;
    _lastMeasurementValid = false;
    _ambientMeasurementValid = false;
    _beerMeasurementValid = false;
    _ambientDiagnosticInitialized = false;
    _beerDiagnosticInitialized = false;
    _ambientDiagnosticFailed = false;
    _beerDiagnosticFailed = false;
    _ambientDiagnosticError = nullptr;
    _beerDiagnosticError = nullptr;
    _ambientDiagnosticUpdatePending = false;
    _beerDiagnosticUpdatePending = false;
    if (_sessionMeasurementState == SessionMeasurementState::READY)
        _sessionMeasurementState = SessionMeasurementState::WAITING_RESULT;
    _immediateMeasurementRequested = true;
}

bool TemperatureSensor::resetSensorAssignments()
{
    if (_conversionInProgress) return false;

    const bool ambientCleared = _sensorStore.clearAmbientSensor();
    const bool beerCleared = _sensorStore.clearBeerSensor();

    if (!ambientCleared || !beerCleared) return false;

    _ambientSensorId = TemperatureSensorId{};
    _beerSensorId = TemperatureSensorId{};
    _ambientTemperature = DEVICE_DISCONNECTED_C;
    _beerTemperature = DEVICE_DISCONNECTED_C;
    _ambientMeasurementValid = false;
    _beerMeasurementValid = false;
    _measurementAttempted = false;
    _lastMeasurementValid = false;
    _discardConversion = false;

    begin();
    return true;
}


bool TemperatureSensor::isConversionInProgress() const
{
    return _conversionInProgress;
}

float TemperatureSensor::getBeerTemperature() const
{
    return _beerTemperature;
}


float TemperatureSensor::getAmbientTemperature() const
{
    return _ambientTemperature;
}

void TemperatureSensor::updateTemperatureDiagnostic(
    bool configured,
    bool found,
    bool valid,
    bool& initialized,
    bool& failed,
    const char*& error,
    bool& updatePending
)
{
    if (!configured) return;

    const bool nowFailed = !found || !valid;
    const char* nowError = !found ? "SENSOR_NOT_FOUND" : "INVALID_MEASUREMENT";

    if (!initialized) {
        initialized = true;
        failed = nowFailed;
        error = nowFailed ? nowError : nullptr;
        if (nowFailed) updatePending = true;
        return;
    }

    if (failed == nowFailed) return;

    failed = nowFailed;
    error = nowFailed ? nowError : nullptr;
    updatePending = true;
}
