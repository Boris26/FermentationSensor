import subprocess
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


class RequestedTemperatureTests(unittest.TestCase):
    def test_request_contract_is_registered_without_beer_or_session_dependencies(self):
        client = (ROOT / "src/network/ServerClient.cpp").read_text()
        coordinator = (ROOT / "src/app/SensorSessionCoordinator.cpp").read_text()

        request = client[client.index('if (type == "REQUEST_TEMPERATURE_MEASUREMENT")'):]
        request = request[:request.index("        return;", request.index("requestId"))]
        self.assertIn('parseStringField(message, "requestId", requestId)', request)
        self.assertNotIn('"beerId"', request)
        self.assertNotIn("finishedBeerId", request)
        self.assertIn("SENSOR_BUSY", request)

        handle = coordinator[coordinator.index("void SensorSessionCoordinator::handleTemperatureRequest"):
                              coordinator.index("void SensorSessionCoordinator::updateInput")]
        self.assertNotIn("isRunning", handle)
        self.assertNotIn("finishedBeerId", handle)
        self.assertNotIn("MONITORING_INACTIVE", handle)
        self.assertIn("TEMPERATURE_REQUEST_LIFETIME_MS", handle)
        self.assertIn("isRegistered", handle)

    def test_partial_results_and_none_values_have_explicit_contract(self):
        transport = (ROOT / "src/app/MeasurementTransport.cpp").read_text()
        sender = (ROOT / "src/network/ServerClient.cpp").read_text()
        sender = sender[sender.index("bool ServerClient::sendMeasurement("):]
        payload = (ROOT / "include/network/MeasurementOutbox.h").read_text()

        self.assertIn("beerValid", transport)
        self.assertIn("ambientValid", transport)
        self.assertIn("beerTemperatureValid", payload)
        self.assertIn("ambientTemperatureValid", payload)
        self.assertIn('message += "null"', sender)

    def test_session_reset_does_not_cancel_requested_temperature(self):
        coordinator = (ROOT / "src/app/SensorSessionCoordinator.cpp").read_text()
        reset = coordinator[coordinator.index("void SensorSessionCoordinator::resetSessionRuntime"):] 
        self.assertNotIn("MONITORING_INACTIVE", reset)
        self.assertNotIn("cancelImmediateMeasurementRequest", reset)

    def test_real_temperature_routine_serializes_conversions_and_preserves_automatic_schedule(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            (path / "Arduino.h").write_text("""
#pragma once
#include <stddef.h>
#include <stdint.h>
unsigned long millis();
struct SerialStub {
    template <typename... Args> void print(Args...) {}
    template <typename... Args> void println(Args...) {}
};
extern SerialStub Serial;
constexpr int HEX = 16;
""")
            (path / "OneWire.h").write_text("""
#pragma once
class OneWire {
public:
    explicit OneWire(uint8_t) {}
};
""")
            (path / "storage").mkdir()
            (path / "storage/TemperatureSensorStore.h").write_text("""
#pragma once
#include "sensors/TemperatureSensorId.h"
class TemperatureSensorStore {
public:
    bool hasAmbientSensor() const { return true; }
    bool hasBeerSensor() const { return true; }
    TemperatureSensorId loadAmbientSensor() const { return TemperatureSensorId{{1}}; }
    TemperatureSensorId loadBeerSensor() const { return TemperatureSensorId{{2}}; }
    bool saveAmbientSensor(const TemperatureSensorId&) { return true; }
    bool saveBeerSensor(const TemperatureSensorId&) { return true; }
    bool clearAmbientSensor() { return true; }
    bool clearBeerSensor() { return true; }
};
""")
            (path / "DallasTemperature.h").write_text("""
#pragma once
#include <assert.h>
#include <string.h>
#include "OneWire.h"
using DeviceAddress = uint8_t[8];
constexpr float DEVICE_DISCONNECTED_C = -127.0f;
extern int conversions;
extern float beerTemperature;
extern unsigned long readyAt;
class DallasTemperature {
public:
    explicit DallasTemperature(OneWire*) {}
    void begin() {}
    void setWaitForConversion(bool wait) { assert(!wait); }
    int getDeviceCount() const { return 2; }
    bool getAddress(DeviceAddress& address, int index) {
        memset(address, 0, sizeof(address));
        address[0] = index + 1;
        return true;
    }
    int getResolution(const DeviceAddress&) const { return 12; }
    void requestTemperatures() {
        assert(millis() >= readyAt);
        readyAt = millis() + 750;
        ++conversions;
    }
    float getTempC(const DeviceAddress& address) {
        assert(millis() >= readyAt);
        return address[0] == 1 ? 17.0f : beerTemperature;
    }
};
""")
            (path / "main.cpp").write_text("""
#include "sensors/TemperatureSensor.h"

SerialStub Serial;
int conversions = 0;
float beerTemperature = 18.0f;
unsigned long readyAt = 0;
unsigned long nowMs = 0;
unsigned long millis() { return nowMs; }

int main() {
    TemperatureSensorStore store;
    TemperatureSensor sensor(2, store);
    sensor.begin();

    assert(!sensor.update());
    nowMs = 300;
    assert(!sensor.update(true));
    assert(!sensor.isOnDemandConversion());
    assert(conversions == 1);
    nowMs = 750;
    assert(sensor.update(true));
    assert(sensor.getBeerTemperature() == 18.0f);

    beerTemperature = 19.0f;
    assert(!sensor.update(true));
    assert(sensor.isOnDemandConversion());
    assert(conversions == 2);
    nowMs = 1499;
    assert(!sensor.update());
    assert(sensor.getBeerTemperature() == 18.0f);
    nowMs = 1500;
    assert(sensor.update());
    assert(sensor.getBeerTemperature() == 19.0f);

    beerTemperature = DEVICE_DISCONNECTED_C;
    assert(!sensor.update(true));
    nowMs = 2250;
    assert(!sensor.update());
    assert(sensor.isOnDemandConversion());
    assert(sensor.isLastMeasurementValid());

    nowMs = 59900;
    assert(!sensor.update(false));
    assert(!sensor.isConversionInProgress());
    nowMs = 61500;
    assert(!sensor.update(false));
    assert(sensor.isConversionInProgress());
    assert(!sensor.isOnDemandConversion());
    assert(conversions == 4);

    // A session start during a conversion discards the old value and waits
    // for the bus before starting the required fresh automatic conversion.
    nowMs = 61600;
    sensor.requestImmediateMeasurement();
    assert(!sensor.update(true));
    assert(conversions == 4);
    nowMs = 62250;
    assert(!sensor.update(true));
    assert(!sensor.isConversionInProgress());
    assert(!sensor.update(true));
    assert(conversions == 5);
}
""")
            executable = path / "test_temperature"
            subprocess.run([
                "g++", "-std=c++14", "-Wall", "-Wextra", "-Werror",
                "-I", str(path), "-I", str(ROOT / "include"),
                str(ROOT / "src/sensors/TemperatureSensor.cpp"), str(path / "main.cpp"),
                "-o", str(executable),
            ], check=True)
            subprocess.run([str(executable)], check=True)
