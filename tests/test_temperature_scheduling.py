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
#include <cassert>
#include <cstring>
extern int conversions, scans, reads, clearCalls;
extern uint32_t nowMs, busStartedAt;
extern bool busConverting, corruptBeer;
extern float nextBeer, convertedBeer;
class OneWire {
    uint8_t selected=0, command=0, index=0, scratch[9]={};
public:
    explicit OneWire(uint8_t) {}
    static uint8_t crc8(const uint8_t* p, uint8_t n) {
        uint8_t crc=0;
        while(n--) { uint8_t v=*p++; for(int i=0;i<8;i++) {
            bool mix=(crc^v)&1; crc>>=1; if(mix) crc^=0x8c; v>>=1;
        }} return crc;
    }
    void reset_search() { assert(!busConverting); }
    bool search(uint8_t*) { assert(!busConverting); ++scans; return false; }
    uint8_t reset() { assert(!busConverting || uint32_t(nowMs-busStartedAt)>=750); return 1; }
    void select(const uint8_t* rom) { selected=rom[1]; }
    void write(uint8_t value) {
        command=value;
        if(value==0x44) {
            assert(!busConverting); busConverting=true; busStartedAt=nowMs;
            if(selected==1) ++conversions;
            convertedBeer=nextBeer;
        }
        if(value==0xBE) {
            assert(busConverting && uint32_t(nowMs-busStartedAt)>=750);
            busConverting=false; ++reads; index=0;
            int16_t raw=int16_t((selected==1?17.0f:convertedBeer)*16);
            memset(scratch,0,9); scratch[0]=raw&255; scratch[1]=uint16_t(raw)>>8;
            scratch[4]=0x7f; scratch[6]=0x0c; scratch[8]=crc8(scratch,8);
            if(selected==2 && corruptBeer) scratch[8]^=1;
        }
    }
    uint8_t read_bit() { return command==0xB4 || uint32_t(nowMs-busStartedAt)>=750; }
    void write_bit(uint8_t) { assert(!busConverting); }
    uint8_t read() { return scratch[index++]; }
};
''',
    "storage/TemperatureSensorStore.h": r'''
#pragma once
#include "sensors/TemperatureSensorId.h"
#include "OneWire.h"
class TemperatureSensorStore {
public:
    bool readAssignments(TemperatureSensorId& a,bool& hasA,TemperatureSensorId& b,bool& hasB) const {
        a.bytes[0]=b.bytes[0]=0x28; a.bytes[1]=1; b.bytes[1]=2;
        a.bytes[7]=OneWire::crc8(a.bytes,7); b.bytes[7]=OneWire::crc8(b.bytes,7);
        hasA=hasB=true; return true;
    }
    bool saveAmbientSensor(const TemperatureSensorId&) { return true; }
    bool saveBeerSensor(const TemperatureSensorId&) { return true; }
    bool clearAmbientSensor() { ++clearCalls; return true; }
    bool clearBeerSensor() { ++clearCalls; return true; }
};
''',
    "DallasTemperature.h": '#pragma once\n#include <stdint.h>\nusing DeviceAddress = uint8_t[8];\nconstexpr float DEVICE_DISCONNECTED_C = -127.0f;\n',

}

HARNESS = r'''
#include "sensors/TemperatureSensor.h"
#include "session/MeasurementSession.h"
#include "config/Config.h"
#include <cassert>
#include <climits>
#include <string>
SerialStub Serial;
uint32_t nowMs = 0, busStartedAt = 0;
float nextBeer=20, convertedBeer=20;
int conversions = 0, scans = 0, reads = 0, clearCalls = 0, deviceCount = 2;
bool busConverting = false, corruptBeer = false;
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
    assert(!sensor.update(requested)); // ambient read, beer conversion starts
    nowMs = busStartedAt + 749;
    assert(!sensor.update(requested));
    nowMs = busStartedAt + 750;
    assert(sensor.update(requested));
    assert(!sensor.isConversionInProgress() && conversions == before);
    assert(sensor.getBeerTemperature() == 20.0f);
}
int main(int argc, char** argv) {
    assert(argc == 2);
    const std::string scenario = argv[1];
    if (scenario == "rollover") nowMs = UINT32_MAX - 499;
    const unsigned long firstStart = nowMs;
    TemperatureSensorStore store;
    TemperatureSensor sensor(2, store);
    sensor.begin();
    assert(!sensor.update()); // bounded boot discovery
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
        assert(!sensor.update(true)); // complete ambient, start addressed beer conversion
        nowMs = busStartedAt + 750;
        assert(!sensor.update(true)); // discard publication, still safely finish bus work
        assert(!sensor.isConversionInProgress() && conversions == 1 && reads == 2);
        start(sensor, true, false); // immediate automatic still wins over pending demand
        finish(sensor, true);
        start(sensor, true, true);
        finish(sensor);
        idle(sensor);
        return 0;
    }
    finish(sensor);
    if (scenario == "interval") {
        for (auto time : {1501UL, 2000UL, 28399UL, 28400UL, 29999UL}) {
            nowMs = time; idle(sensor); idle(sensor);
        }
        nowMs = TEMPERATURE_INTERVAL_MS;
        start(sensor, false, false);
        assert(!sensor.update() && conversions == 2);
        finish(sensor);
        idle(sensor);
        nowMs = 59999; idle(sensor);
        nowMs = 60000; start(sensor, false, false);
    } else if (scenario == "immediate") {
        nowMs = 2000;
        sensor.requestImmediateMeasurement();
        start(sensor, true, false);
        finish(sensor);
        idle(sensor);
        nowMs = 31999; idle(sensor);
        nowMs = 32000; start(sensor, false, false);
    } else if (scenario == "demand-between") {
        nowMs = 10000; start(sensor, true, true);
        finish(sensor);
        idle(sensor);
        nowMs = 29999; idle(sensor);
        nowMs = 30000; start(sensor, false, false);
        finish(sensor);
        idle(sensor);
        nowMs = 60000; start(sensor, false, false);
    } else if (scenario == "demand-due" || scenario == "demand-guard") {
        if (scenario == "demand-guard") {
            nowMs = 28401; idle(sensor, true);
            nowMs = 29999; idle(sensor, true);
        }
        nowMs = 30000; start(sensor, true, false);
        finish(sensor, true);
        start(sensor, true, true); // caller keeps its request pending until its own conversion starts
        finish(sensor);
        idle(sensor);
        nowMs = 59999; idle(sensor);
        nowMs = 60000; start(sensor, true, false);
    } else if (scenario == "guard-boundary") {
        nowMs = 28400; start(sensor, true, true); // exactly 1600 ms left
        finish(sensor);
        nowMs = 29950; idle(sensor, true);
        nowMs = 30000; start(sensor, true, false);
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
        assert(scans == scansBefore);
        // Known ROM recovery does not enumerate the bus.
        start(sensor, true, false); // refresh requests automatic validation, even with demand pending
        sensor.refresh();
        assert(scans == scansBefore);
        assert(!sensor.resetSensorAssignments() && clearCalls == 0);
        finish(sensor);
        assert(sensor.resetSensorAssignments());
        assert(clearCalls == 2 && scans == scansBefore);
        assert(!sensor.update()); // bounded explicit rediscovery
        start(sensor, true, false);
        finish(sensor);
        const uint32_t resetStart = busStartedAt - 750;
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
        nowMs = 4000; sensor.requestImmediateMeasurement();
        start(sensor, false, false); finish(sensor);
        session.handleButtonPress(); assert(session.isPaused());
        nowMs = 5600; idle(sensor);
        nowMs = 6000; start(sensor, true, true); finish(sensor);
        assert(session.isPaused());
        nowMs = 34000; start(sensor, false, false); finish(sensor);
        session.handleButtonPress(); assert(session.isRunning());
        nowMs = 36000; sensor.requestImmediateMeasurement();
        start(sensor, false, false); finish(sensor);
        session.stop(); assert(session.getState() == MeasurementState::IDLE);
        nowMs = 38000; idle(sensor);
        nowMs = 66000; start(sensor, false, false);
    } else if (scenario == "rollover") {
        idle(sensor); // completion crossed ULONG_MAX
        nowMs = firstStart + TEMPERATURE_INTERVAL_MS - 1601;
        start(sensor, true, true); finish(sensor);
        nowMs = firstStart + TEMPERATURE_INTERVAL_MS - 1; idle(sensor, true);
        nowMs = firstStart + TEMPERATURE_INTERVAL_MS; start(sensor, true, false);
        finish(sensor);
        idle(sensor);
    } else if (scenario == "long-interval") {
        sensor.setMeasurementIntervalMs(600000);
        sensor.setMeasurementMaxAgeMs(2000);
        nowMs = 599999;
        idle(sensor);
        assert(sensor.isBeerLastMeasurementValid() && sensor.isAmbientLastMeasurementValid());
        assert(sensor.isBeerSensorConnected() && sensor.isAmbientSensorConnected());
        assert(sensor.isBusScanFresh());
        nowMs = 600000;
        start(sensor, true, false);
        assert(sensor.isBeerLastMeasurementValid() && sensor.isAmbientLastMeasurementValid());
        finish(sensor, true);
        assert(sensor.isLastMeasurementValid());
    } else if (scenario == "late-update") {
        nowMs = 300000; start(sensor, true, false);
        finish(sensor);
        idle(sensor); // no catch-up burst for the missed intervals
        nowMs = 329999; idle(sensor);
        nowMs = 330000; start(sensor, false, false);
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
    "session-transitions", "rollover", "long-interval", "late-update",
):
    add_scenario(scenario)


if __name__ == "__main__":
    unittest.main()
