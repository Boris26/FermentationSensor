import subprocess
import tempfile
import unittest
from pathlib import Path

from test_temperature_cancellation import run_cancellation_scenario
from test_temperature_scheduling import STUBS
from support.temperature_wire_harness import WIRE, STORE


ROOT = Path(__file__).resolve().parents[1]


class RequestedTemperatureTests(unittest.TestCase):
    def test_request_contract_is_registered_without_beer_or_session_dependencies(self):
        client = (ROOT / "src/network/ServerClient.cpp").read_text()
        coordinator = (ROOT / "src/app/SensorSessionCoordinator.cpp").read_text()

        request = client[client.index('if (type.stringEquals("REQUEST_TEMPERATURE_MEASUREMENT"))'):]
        request = request[:request.index("        return;", request.index("requestId"))]
        self.assertIn('root.member("requestId").copyString', request)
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
        run_cancellation_scenario("on-demand-during-stop")

    def test_real_temperature_routine_serializes_conversions_and_preserves_automatic_schedule(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            stubs = dict(STUBS)
            stubs["OneWire.h"] = WIRE
            stubs["storage/TemperatureSensorStore.h"] = STORE
            stubs["DallasTemperature.h"] = "#pragma once\n#include <stdint.h>\nusing DeviceAddress = uint8_t[8];\nconstexpr float DEVICE_DISCONNECTED_C = -127;\n"
            for name, body in stubs.items():
                file = path / name
                file.parent.mkdir(parents=True, exist_ok=True)
                file.write_text(body)
            (path / "main.cpp").write_text(r"""
#include "sensors/TemperatureSensor.h"
SerialStub Serial;
uint32_t nowMs = 0;
unsigned long millis() { return nowMs; }
namespace wire { Device devices[2]; int operations=0, searches=0, conversions=0, reads=0; bool failSearch=false; }
int main() {
    TemperatureSensorStore store;
    TemperatureSensor sensor(2, store);
    wire::devices[1].value = 18;
    sensor.begin();
    for (int i=0; i<20 && sensor.isDiscoveryInProgress(); ++i) sensor.update();
    assert(!sensor.isDiscoveryInProgress());
    assert(!sensor.update());
    nowMs = 300;
    assert(!sensor.update(true));
    assert(!sensor.isOnDemandConversion());
    assert(wire::conversions == 1);
    nowMs = 750;
    assert(!sensor.update(true));
    assert(wire::conversions == 2);
    nowMs = 1500;
    assert(sensor.update(true));
    assert(sensor.getBeerTemperature() == 18);

    wire::devices[1].value = 19;
    assert(!sensor.update(true));
    assert(sensor.isOnDemandConversion());
    assert(wire::conversions == 3);
    nowMs = 2249;
    assert(!sensor.update());
    assert(sensor.getBeerTemperature() == 18);
    nowMs = 2250;
    assert(!sensor.update());
    nowMs = 3000;
    assert(sensor.update());
    assert(sensor.getBeerTemperature() == 19);
    assert(sensor.completedMeasurement().onDemand);

    wire::devices[1].failConvert = true;
    assert(!sensor.update(true));
    nowMs = 3750;
    assert(!sensor.update());
    nowMs = 3850;
    assert(!sensor.update());
    assert(!sensor.isBeerLastMeasurementValid());
    nowMs = 4500;
    assert(!sensor.update());
    assert(sensor.isOnDemandConversion());
    assert(!sensor.isLastMeasurementValid());
    assert(sensor.completedMeasurement().ambient.valid);
    assert(!sensor.completedMeasurement().beer.valid);
    assert(!sensor.isBeerLastMeasurementValid());

    nowMs = 59900;
    assert(!sensor.update(true)); // Too close to the automatic deadline.
    assert(!sensor.isConversionInProgress());
    wire::devices[1].failConvert = false;
    nowMs = 60000;
    assert(!sensor.update(false));
    assert(sensor.isConversionInProgress());
    assert(!sensor.isOnDemandConversion());
    assert(wire::conversions == 7);

    // A session start during a conversion discards the old cycle and waits
    // for both addressed transactions before the fresh session cycle starts.
    const uint32_t previous = sensor.completedMeasurement().sequence;
    nowMs = 60100;
    sensor.requestImmediateMeasurement();
    assert(!sensor.update(true));
    assert(wire::conversions == 7);
    nowMs = 60750;
    assert(!sensor.update(true));
    nowMs = 61500;
    assert(!sensor.update(true));
    assert(!sensor.isConversionInProgress());
    assert(sensor.completedMeasurement().sequence == previous);
    assert(!sensor.update(true));
    assert(wire::conversions == 9);
    assert(!sensor.isOnDemandConversion());
    nowMs = 62250; sensor.update();
    nowMs = 63000; assert(sensor.update());
    assert(sensor.isSessionMeasurementReady());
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
