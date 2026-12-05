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

    const int sensorCount =
        _sensors.getDeviceCount();

    Serial.print("DS18B20 sensors found: ");
    Serial.println(sensorCount);

    if (_sensorStore.hasAmbientSensor()) {
        _ambientSensorId =
            _sensorStore.loadAmbientSensor();

        Serial.print("Stored ambient sensor: ");

        DeviceAddress address;

        for (uint8_t i = 0; i < 8; ++i) {
            address[i] = _ambientSensorId.bytes[i];
        }

        printSensorAddress(address);
        Serial.println();
    }

    if (_sensorStore.hasBeerSensor()) {
        _beerSensorId =
            _sensorStore.loadBeerSensor();

        Serial.print("Stored beer sensor: ");

        DeviceAddress address;

        for (uint8_t i = 0; i < 8; ++i) {
            address[i] = _beerSensorId.bytes[i];
        }

        printSensorAddress(address);
        Serial.println();
    }

    for (int i = 0; i < sensorCount; ++i) {
        DeviceAddress address;

        if (!_sensors.getAddress(address, i)) {
            continue;
        }

        Serial.print("Sensor ");
        Serial.print(i);
        Serial.print(" address: ");

        printSensorAddress(address);
        Serial.println();
    }

    // Wenn noch kein Ambient-Sensor bekannt ist
    // und genau ein Sensor angeschlossen ist,
    // wird dieser als Ambient-Sensor gelernt.
    if (
        !_ambientSensorId.isValid() &&
        sensorCount == 1
    ) {
        DeviceAddress address;

        if (_sensors.getAddress(address, 0)) {
            const TemperatureSensorId sensorId =
                toSensorId(address);

            if (_sensorStore.saveAmbientSensor(sensorId)) {
                _ambientSensorId = sensorId;

                Serial.print(
                    "Ambient sensor learned: "
                );

                printSensorAddress(address);
                Serial.println();
            }
        }
    }

    // Wenn Ambient bekannt ist, suchen wir nach
    // weiteren Sensoren.
    //
    // Genau ein weiterer Sensor:
    // -> als Beer-Sensor lernen.
    //
    // Mehrere unbekannte Sensoren:
    // -> keine automatische Zuordnung.
    if (_ambientSensorId.isValid()) {
        int unknownCount = 0;

        TemperatureSensorId unknownSensorId;
        DeviceAddress unknownAddress;

        for (int i = 0; i < sensorCount; ++i) {
            DeviceAddress address;

            if (!_sensors.getAddress(address, i)) {
                continue;
            }

            const TemperatureSensorId sensorId =
                toSensorId(address);

            if (sensorId.equals(_ambientSensorId)) {
                continue;
            }

            ++unknownCount;

            unknownSensorId = sensorId;

            for (uint8_t j = 0; j < 8; ++j) {
                unknownAddress[j] = address[j];
            }
        }

        if (unknownCount == 1) {
            if (
                !_beerSensorId.isValid() ||
                !unknownSensorId.equals(_beerSensorId)
            ) {
                if (
                    _sensorStore.saveBeerSensor(
                        unknownSensorId
                    )
                ) {
                    _beerSensorId =
                        unknownSensorId;

                    Serial.print(
                        "Beer sensor learned: "
                    );

                    printSensorAddress(
                        unknownAddress
                    );

                    Serial.println();
                }
            }
        }
        else if (unknownCount > 1) {
            Serial.println(
                "Multiple unknown temperature sensors found."
            );
        }
    }

    // Aktuellen Verbindungsstatus ausgeben.
    if (_ambientSensorId.isValid()) {
        Serial.print("Ambient sensor: ");

        if (isSensorConnected(_ambientSensorId)) {
            Serial.println("connected");
        }
        else {
            Serial.println("disconnected");
        }
    }

    if (_beerSensorId.isValid()) {
        Serial.print("Beer sensor: ");

        if (isSensorConnected(_beerSensorId)) {
            Serial.println("connected");
        }
        else {
            Serial.println("disconnected");
        }
    }

    // Take one real reading immediately after boot. This confirms both stored
    // sensor identities early and lets the steady-state readiness check use the
    // cached measurement result instead of repeatedly scanning the OneWire bus.
    _immediateMeasurementRequested = true;
}

bool TemperatureSensor::update(bool onDemandRequested)
{
    const unsigned long now =
        millis();

    if (!_conversionInProgress) {
        const unsigned long elapsedMs = now - _lastMeasurementMs;
        const bool automaticDue = _immediateMeasurementRequested || elapsedMs >= TEMPERATURE_INTERVAL_MS;
        // Allow for OneWire setup and loop time before the next automatic conversion.
        if (!automaticDue && (!onDemandRequested ||
                TEMPERATURE_INTERVAL_MS - elapsedMs < AUTOMATIC_CONVERSION_GUARD_MS)) {
            return false;
        }

        _conversionOnDemand = !automaticDue;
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


    for (int i = 0; i < sensorCount; ++i) {
        DeviceAddress address;


        if (!_sensors.getAddress(address, i)) {
            continue;
        }


        const float temperature =
            _sensors.getTempC(address);


        if (isAmbientSensor(address)) {
            if (temperature == DEVICE_DISCONNECTED_C || !isfinite(temperature)) {
                Serial.println(
                    "Ambient temperature sensor returned an invalid value."
                );

                continue;
            }

            _ambientTemperature =
                temperature;

            ambientMeasurementReceived =
                true;
        }
        else if (isBeerSensor(address)) {
            if (temperature == DEVICE_DISCONNECTED_C || !isfinite(temperature)) {
                Serial.println(
                    "Beer temperature sensor returned an invalid value."
                );

                continue;
            }

            _beerTemperature =
                temperature;

            beerMeasurementReceived =
                true;
        }
        else {
            Serial.print(
                "Unknown sensor "
            );
        }
    }


    const bool valid = ambientMeasurementReceived && beerMeasurementReceived;
    if (!_conversionOnDemand) {
        _measurementAttempted = true;
        _lastMeasurementValid = valid;
    }

    return valid;
}

void TemperatureSensor::requestImmediateMeasurement()
{
    // A conversion which started before the session transition must not
    // provide its cached result as the session's initial measurement.
    _discardConversion = _conversionInProgress;
    _immediateMeasurementRequested = true;
}

void TemperatureSensor::cancelImmediateMeasurementRequest()
{
    _immediateMeasurementRequested = false;
    _discardConversion = _conversionInProgress;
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
)
{
    TemperatureSensorId sensorId;

    for (uint8_t i = 0; i < 8; ++i) {
        sensorId.bytes[i] = address[i];
    }

    return sensorId;
}

bool TemperatureSensor::isAmbientSensor(
    const DeviceAddress& address
)
{
    if (!_ambientSensorId.isValid()) {
        return false;
    }

    return _ambientSensorId.equals(
        toSensorId(address)
    );
}

bool TemperatureSensor::isBeerSensor(
    const DeviceAddress& address
)
{
    if (!_beerSensorId.isValid()) {
        return false;
    }

    return _beerSensorId.equals(
        toSensorId(address)
    );
}

bool TemperatureSensor::isSensorConnected(
    const TemperatureSensorId& sensorId
)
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

void TemperatureSensor::refresh()
{
    if (_conversionInProgress) {
        return;
    }

    _sensors.begin();

    // A rediscovery invalidates the previous measurement-health result. The
    // following readiness check may use the newly discovered addresses, and a
    // fresh asynchronous conversion is requested immediately afterwards.
    _measurementAttempted = false;
    _lastMeasurementValid = false;
    _immediateMeasurementRequested = true;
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
