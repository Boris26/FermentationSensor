"""Behavioural scheduler tests: real TemperatureSensor, controlled unsigned clock."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
STUBS = {
    "Arduino.h": r'''
#pragma once
#include <stddef.h>
#include <stdint.h>
unsigned long millis();
struct SerialStub {
    template<class... T> void print(T...) {}
    template<class... T> void println(T...) {}
};
extern SerialStub Serial;
constexpr int HEX = 16;
''',
    "OneWire.h": r'''
#pragma once
#include <stdint.h>
class OneWire { public: explicit OneWire(uint8_t) {} };
''',
    "network/SerialLogger.h": '#pragma once\n',
    "storage/TemperatureSensorStore.h": r'''
#pragma once
#include "sensors/TemperatureSensorId.h"
extern int clearCalls;
class TemperatureSensorStore {
public:
    bool hasAmbientSensor() const { return true; }
    bool hasBeerSensor() const { return true; }
    TemperatureSensorId loadAmbientSensor() const { return TemperatureSensorId{{1}}; }
    TemperatureSensorId loadBeerSensor() const { return TemperatureSensorId{{2}}; }
    bool saveAmbientSensor(const TemperatureSensorId&) { return true; }
    bool saveBeerSensor(const TemperatureSensorId&) { return true; }
    bool clearAmbientSensor() { ++clearCalls; return true; }
    bool clearBeerSensor() { ++clearCalls; return true; }
};
''',
    "DallasTemperature.h": r'''
#pragma once
#include "Arduino.h"
#include "OneWire.h"
#include <cassert>
#include <cstring>
using DeviceAddress = uint8_t[8];
constexpr float DEVICE_DISCONNECTED_C = -127.0f;
extern int conversions, scans, reads, deviceCount;
extern unsigned long busStartedAt;
extern bool busConverting;
class DallasTemperature {
public:
    explicit DallasTemperature(OneWire*) {}
    void begin() { assert(!busConverting); ++scans; }
    void setWaitForConversion(bool wait) { assert(!wait); }
    int getDeviceCount() const { return deviceCount; }
    bool getAddress(DeviceAddress& address, int index) const {
        std::memset(address, 0, sizeof(address)); address[0] = index + 1; return true;
    }
    int getResolution(const DeviceAddress&) const { return 12; }
    void requestTemperatures() {
        // Catch overlapping starts, including a second start after 750 ms
        // without consuming the previous asynchronous result first.
        assert(!busConverting);
        busConverting = true; busStartedAt = millis(); ++conversions;
    }
    float getTempC(const DeviceAddress& address) {
        assert(millis() - busStartedAt >= 750);
        ++reads;
        if (address[0] == 2) busConverting = false;
        return address[0] == 1 ? 17.0f : 20.0f;
    }
};
''',
}

HARNESS = r'''
#include "sensors/TemperatureSensor.h"
#include "session/MeasurementSession.h"
#include "config/Config.h"
#include <cassert>
#include <climits>
#include <string>
SerialStub Serial;
unsigned long nowMs = 0, busStartedAt = 0;
int conversions = 0, scans = 0, reads = 0, clearCalls = 0, deviceCount = 2;
bool busConverting = false;
unsigned long millis() { return nowMs; }
void start(TemperatureSensor& sensor, bool requested, bool onDemand) {
    int before = conversions;
    unsigned long beforeMs = millis();
    assert(!sensor.update(requested));
    assert(sensor.isConversionInProgress());
    assert(sensor.isOnDemandConversion() == onDemand);
    assert(conversions == before + 1 && millis() == beforeMs);
}
void idle(TemperatureSensor& sensor, bool requested = false) {
    int before = conversions;
    unsigned long beforeMs = millis();
    assert(!sensor.update(requested));
    assert(!sensor.isConversionInProgress());
    assert(conversions == before && millis() == beforeMs);
}
void finish(TemperatureSensor& sensor, bool requested = false) {
    int before = conversions;
    nowMs = busStartedAt + 749;
    assert(!sensor.update(requested));
    assert(sensor.isConversionInProgress() && conversions == before);
    nowMs = busStartedAt + 750;
    assert(sensor.update(requested));
    assert(!sensor.isConversionInProgress() && conversions == before);
    assert(sensor.getBeerTemperature() == 20.0f);
}
int main(int argc, char** argv) {
    assert(argc == 2);
    const std::string scenario = argv[1];
    if (scenario == "rollover") nowMs = ULONG_MAX - 499;
    const unsigned long firstStart = nowMs;
    TemperatureSensorStore store;
    TemperatureSensor sensor(2, store);
    sensor.begin();
    start(sensor, false, false); // begin always requests an immediate automatic conversion
    if (scenario == "pending-during-automatic") {
        nowMs += 300;
        assert(!sensor.update(true));
        assert(!sensor.isOnDemandConversion() && conversions == 1);
        finish(sensor, true);
        start(sensor, true, true);
        finish(sensor);
        idle(sensor);
        return 0;
    }
    if (scenario == "immediate-during-automatic") {
        nowMs += 300;
        sensor.requestImmediateMeasurement();
        sensor.requestImmediateMeasurement(); // requests coalesce
        assert(!sensor.update(true) && conversions == 1);
        nowMs = busStartedAt + 750;
        assert(!sensor.update(true)); // discard the pre-transition automatic result
        assert(!sensor.isConversionInProgress() && conversions == 1 && reads == 0);
        // The hardware conversion is done; no scratchpad read is required for a discarded result.
        busConverting = false;
        start(sensor, true, false); // immediate automatic still wins over pending demand
        finish(sensor, true);
        start(sensor, true, true);
        finish(sensor);
        idle(sensor);
        return 0;
    }
    finish(sensor);
    if (scenario == "interval") {
        for (auto time : {751UL, 1000UL, 59199UL, 59200UL, 59999UL}) {
            nowMs = time; idle(sensor); idle(sensor);
        }
        nowMs = TEMPERATURE_INTERVAL_MS;
        start(sensor, false, false);
        assert(!sensor.update() && conversions == 2);
        finish(sensor);
        idle(sensor);
        nowMs = 119999; idle(sensor);
        nowMs = 120000; start(sensor, false, false);
    } else if (scenario == "immediate") {
        nowMs = 1000;
        sensor.requestImmediateMeasurement();
        start(sensor, true, false);
        finish(sensor);
        idle(sensor);
        nowMs = 60999; idle(sensor);
        nowMs = 61000; start(sensor, false, false);
    } else if (scenario == "demand-between") {
        nowMs = 10000; start(sensor, true, true);
        finish(sensor);
        idle(sensor);
        nowMs = 59999; idle(sensor);
        nowMs = 60000; start(sensor, false, false);
        finish(sensor);
        idle(sensor);
        nowMs = 120000; start(sensor, false, false);
    } else if (scenario == "demand-due" || scenario == "demand-guard") {
        if (scenario == "demand-guard") {
            nowMs = 59201; idle(sensor, true);
            nowMs = 59999; idle(sensor, true);
        }
        nowMs = 60000; start(sensor, true, false);
        finish(sensor, true);
        start(sensor, true, true); // caller keeps its request pending until its own conversion starts
        finish(sensor);
        idle(sensor);
        nowMs = 119999; idle(sensor);
        nowMs = 120000; start(sensor, true, false);
    } else if (scenario == "guard-boundary") {
        nowMs = 59200; start(sensor, true, true); // exactly 800 ms left
        finish(sensor);
        nowMs = 59950; idle(sensor, true);
        nowMs = 60000; start(sensor, true, false);
    } else if (scenario == "pending-during-demand" || scenario == "immediate-during-demand") {
        nowMs = 10000; start(sensor, true, true);
        nowMs = 10300;
        if (scenario == "immediate-during-demand") sensor.requestImmediateMeasurement();
        assert(!sensor.update(true) && conversions == 2 && sensor.isOnDemandConversion());
        finish(sensor, true);
        assert(sensor.isOnDemandConversion());
        if (scenario == "immediate-during-demand") {
            start(sensor, false, false); // the requested result was preserved; now run the immediate request
            finish(sensor);
        }
        idle(sensor); // request was consumed, so don't pass true again
    } else if (scenario == "scan-reset") {
        nowMs = 10000; start(sensor, true, true);
        const int scansBefore = scans;
        sensor.refresh();
        assert(scans == scansBefore);
        assert(!sensor.resetSensorAssignments() && clearCalls == 0);
        finish(sensor);
        sensor.refresh();
        assert(scans == scansBefore + 1);
        assert(sensor.getLastBusScanMs() == nowMs);
        start(sensor, true, false); // refresh requests automatic validation, even with demand pending
        sensor.refresh();
        assert(scans == scansBefore + 1);
        assert(!sensor.resetSensorAssignments() && clearCalls == 0);
        finish(sensor);
        assert(sensor.resetSensorAssignments());
        assert(clearCalls == 2 && scans == scansBefore + 2);
        start(sensor, true, false);
        finish(sensor);
        const unsigned long resetStart = busStartedAt;
        nowMs = resetStart + TEMPERATURE_INTERVAL_MS - 1; idle(sensor);
        ++nowMs; start(sensor, false, false);
    } else if (scenario == "session-transitions") {
        // Exercise the real session states and the existing coordinator hooks:
        // requestImmediateMeasurement only on entry into RUNNING.
        MeasurementSession session;
        session.begin(); assert(session.getState() == MeasurementState::IDLE);
        nowMs = 2000; start(sensor, true, true); finish(sensor);
        assert(session.getState() == MeasurementState::IDLE);
        session.handleButtonPress(); assert(session.isRunning());
        nowMs = 3000; sensor.requestImmediateMeasurement();
        start(sensor, false, false); finish(sensor);
        session.handleButtonPress(); assert(session.isPaused());
        nowMs = 4000; idle(sensor);
        nowMs = 4500; start(sensor, true, true); finish(sensor);
        assert(session.isPaused());
        nowMs = 63000; start(sensor, false, false); finish(sensor);
        session.handleButtonPress(); assert(session.isRunning());
        nowMs = 64000; sensor.requestImmediateMeasurement();
        start(sensor, false, false); finish(sensor);
        session.stop(); assert(session.getState() == MeasurementState::IDLE);
        nowMs = 65000; idle(sensor);
        nowMs = 124000; start(sensor, false, false);
    } else if (scenario == "rollover") {
        idle(sensor); // completion crossed ULONG_MAX
        nowMs = firstStart + TEMPERATURE_INTERVAL_MS - 801;
        start(sensor, true, true); finish(sensor);
        nowMs = firstStart + TEMPERATURE_INTERVAL_MS - 1; idle(sensor, true);
        nowMs = firstStart + TEMPERATURE_INTERVAL_MS; start(sensor, true, false);
        finish(sensor);
        idle(sensor);
    } else if (scenario == "late-update") {
        nowMs = 300000; start(sensor, true, false);
        finish(sensor);
        idle(sensor); // no catch-up burst for the missed intervals
        nowMs = 359999; idle(sensor);
        nowMs = 360000; start(sensor, false, false);
    } else assert(false);
}
'''


class TemperatureSchedulingTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.directory.cleanup)
        directory = Path(cls.directory.name)
        for name, content in STUBS.items():
            path = directory / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content)
        harness = directory / "scheduler.cpp"
        harness.write_text(HARNESS)
        cls.executable = directory / "scheduler"
        subprocess.run([
            "g++", "-std=c++14", "-Wall", "-Wextra", "-Werror", "-I", str(directory),
            "-I", str(ROOT / "include"), str(harness),
            str(ROOT / "src/sensors/TemperatureSensor.cpp"),
            str(ROOT / "src/session/MeasurementSession.cpp"),
            "-o", str(cls.executable),
        ], check=True)

    def run_scenario(self, name):
        subprocess.run([str(self.executable), name], check=True, timeout=5)


def add_scenario(name):
    def test(self):
        self.run_scenario(name)
    setattr(TemperatureSchedulingTests, "test_" + name.replace("-", "_"), test)


for scenario in (
    "interval", "immediate", "demand-between", "demand-due", "demand-guard",
    "guard-boundary", "pending-during-automatic", "pending-during-demand",
    "immediate-during-automatic", "immediate-during-demand", "scan-reset",
    "session-transitions", "rollover", "late-update",
):
    add_scenario(scenario)


if __name__ == "__main__":
    unittest.main()
