"""Pressure lifecycle and wire behaviour with real acquisition/transport code.

To isolate unrelated socket/session dependencies, compile the verbatim production
sendMeasurement and queueTemperatureIfEligible method bodies against small facades.
"""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
STUBS = {
    "Arduino.h": r'''
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
class String {
    std::string value;
public:
    String() = default;
    String(const char* text): value(text) {}
    String(unsigned long n): value(std::to_string(n)) {}
    String(unsigned int n): value(std::to_string(n)) {}
    String(int n): value(std::to_string(n)) {}
    String(float n, int digits) { char text[64]; std::snprintf(text,sizeof(text),"%.*f",digits,n); value=text; }
    void reserve(size_t n) { value.reserve(n); }
    bool isEmpty() const { return value.empty(); }
    const char* c_str() const { return value.c_str(); }
    bool operator==(const String& other) const { return value==other.value; }
    String& operator+=(const String& other) { value += other.value; return *this; }
};
extern unsigned long nowMs;
inline unsigned long millis() { return nowMs; }
inline void delay(unsigned long duration) { nowMs += duration; }
struct SerialStub {
    template<class... T> void print(T...) {}
    template<class... T> void println(T...) {}
};
extern SerialStub Serial;
''',
    "Wire.h": r'''
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
class TwoWire {
public:
    bool fail = false, shortRead = false;
    uint16_t raw = 8192;
    unsigned calls = 0;
    size_t index = 0;
    std::vector<uint8_t> bytes;
    void begin() {}
    void beginTransmission(uint8_t) {}
    size_t write(const uint8_t*, size_t n) { ++calls; return n; }
    int endTransmission() { return fail ? 4 : 0; }
    uint8_t requestFrom(uint8_t, uint8_t) {
        index=0;
        const uint16_t encoded = raw << 2;
        bytes={0,static_cast<uint8_t>(encoded>>8),static_cast<uint8_t>(encoded),0,0,0,0};
        return shortRead ? 6 : 7;
    }
    int available() { return bytes.size()-index; }
    int read() { return bytes.at(index++); }
};
extern TwoWire Wire;
''',
    "network/ServerClient.h": r'''
#pragma once
#include "Arduino.h"
#include "network/MeasurementOutbox.h"
#include <cassert>
struct DeviceIdentity { String getDeviceId() const { return "test-device"; } };
class ServerClient {
public:
    bool _measurementProtocolV2=false;
    String _assignmentId;
    bool measurementProtocolV2() const { return _measurementProtocolV2; }
    const String& assignmentId() const { return _assignmentId; }
    bool takeMeasurementRejection(uint32_t&,String&,String&) { return false; }
    void recordMeasurementRejection(uint32_t,const String&) {}
    bool _connected = true, _registered = true;
    bool _hasPendingMeasurementAssignment = false;
    void* _webSocketClient = this;
    DeviceIdentity _deviceIdentity;
    std::string wire;
    unsigned sends = 0;
    bool sendMeasurement(const OutboxEntry&, uint32_t, const String& = "");
    bool sendTextMessage(const String& message, const char*, bool) {
        wire=message.c_str(); ++sends; return true;
    }
    void sendTemperatureRequestError(const String&, const char*) { assert(false); }
    bool takeMeasurementAcknowledgement(uint32_t&,String* = nullptr) { return false; }
    bool isConnected() const { return _connected; }
    bool isRegistered() const { return _registered; }
};
''',
}

PREFIX = r'''
#include <cassert>
#include <climits>
#include <string>
#include "sensors/PressureSensor.h"
#include "sensors/TemperatureSnapshot.h"
#include "app/MeasurementTransport.h"
#include "network/ServerClient.h"
#include "session/MeasurementSession.h"
#include "network/TemperatureTransmissionPolicy.h"
SerialStub Serial;
TwoWire Wire;
unsigned long nowMs = 0;
class Sequences : public MeasurementSequenceSource {
public:
    uint32_t value = 0;
    bool next(uint32_t& result) override { result=++value; return true; }
};
class SensorSessionCoordinator {
public:
    struct Temperatures {
        bool isSessionMeasurementReady() const { return true; }
        void acknowledgeSessionMeasurement() {}
        float getBeerTemperature() const { return 20; }
        float getAmbientTemperature() const { return 18; }
    } _temperatureSensor;
    bool _sessionInitialized=true, _sensorsReady=true, _initialMeasurementPending=true;
    MeasurementSession& _session;
    MeasurementTransport& _transport;
    TemperatureTransmissionPolicy _temperaturePolicy{1.0f};
    SensorSessionCoordinator(MeasurementSession& session, MeasurementTransport& transport):
        _session(session),_transport(transport) {}
    void queueTemperatureIfEligible(bool sequenceReady, bool newMeasurement,
        const TemperatureMeasurement& measurement);
};
'''

HARNESS = r'''
TemperatureMeasurement temperatureSnapshot() {
    TemperatureMeasurement result;
    result.beer.celsius=20; result.beer.valid=true;
    result.ambient.celsius=18; result.ambient.valid=true;
    return result;
}
void assertPressure(const ServerClient& server, bool expected, const char* value="") {
    assert(server.wire.find("\"type\":\"TEMPERATURE_MEASUREMENT\"") != std::string::npos);
    assert(server.wire.find("\"beerTemperature\":20.0") != std::string::npos);
    assert((server.wire.find("\"pressurePa\":") != std::string::npos) == expected);
    if (expected) assert(server.wire.find(std::string("\"pressurePa\":") + value) != std::string::npos);
    assert(server.wire.find("pressureValidForMs") == std::string::npos);
}
void read(PressureSensor& sensor) {
    nowMs += 100;
    unsigned long before = nowMs;
    sensor.update();
    assert(nowMs == before+30); // unchanged driver conversion delay
    assert(sensor.lastSuccessfulMeasurementMs() == nowMs);
    assert(sensor.hasFreshMeasurement(nowMs));
}
int main(int argc, char** argv) {
    assert(argc==2);
    std::string scenario=argv[1];
    if (scenario=="rollover" || scenario=="queued-rollover") nowMs=ULONG_MAX-150;
    if (scenario=="zero-timestamp") nowMs=ULONG_MAX-129;
    PressureSensor sensor;
    sensor.begin();
    assert(sensor.isAvailable() && !sensor.hasFreshMeasurement(nowMs));
    Sequences sequences;
    MeasurementOutbox outbox(5000,sequences);
    ServerClient server;
    MeasurementTransport transport(server,outbox,sensor,sequences);
    MeasurementSession session;
    session.begin();
    SensorSessionCoordinator coordinator(session,transport);
    auto requested = [&] { transport.sendRequestedTemperature("request",20,true,18,true); };
    if (scenario=="initialized-idle") {
        requested(); assertPressure(server,false);
        assert(!sensor.hasReadAttempted() && Wire.calls==0);
        assert(server.wire.find("\"requestId\":\"request\"") != std::string::npos);
        return 0;
    }
    sensor.onSessionRunning();
    if (scenario=="negative") Wire.raw=4096;
    read(sensor);
    assert(sensor.isLastReadValid() && sensor.measurementMaxAgeMs()==300);
    if (scenario=="first-read" || scenario=="zero" || scenario=="negative" || scenario=="zero-timestamp") {
        if (scenario=="zero-timestamp") assert(sensor.lastSuccessfulMeasurementMs()==0);
        requested(); assertPressure(server,true,scenario=="negative" ? "-250.00" : "0.00");
    } else if (scenario=="command-error" || scenario=="short-read") {
        unsigned long successful=sensor.lastSuccessfulMeasurementMs();
        Wire.fail=scenario=="command-error"; Wire.shortRead=scenario=="short-read";
        nowMs+=100; sensor.update();
        assert(sensor.isAvailable() && !sensor.isLastReadValid());
        assert(!sensor.hasFreshMeasurement(nowMs));
        assert(sensor.lastSuccessfulMeasurementMs()==successful);
        requested(); assertPressure(server,false);
        Wire.fail=false; Wire.shortRead=false; Wire.raw=4096;
        read(sensor); requested(); assertPressure(server,true,"-250.00");
    } else if (scenario=="expiry" || scenario=="rollover") {
        nowMs=sensor.lastSuccessfulMeasurementMs()+300;
        requested(); assertPressure(server,true,"0.00");
        ++nowMs; requested(); assertPressure(server,false);
        assert(sensor.isAvailable() && sensor.isLastReadValid());
        read(sensor); requested(); assertPressure(server,true,"0.00");
    } else if (scenario=="paused" || scenario=="stop-restart") {
        if (scenario=="paused") {
            session.handleButtonPress(); session.handleButtonPress(); assert(session.isPaused());
            sensor.onSessionPaused();
        } else sensor.onSessionStopped();
        assert(sensor.isAvailable() && !sensor.hasFreshMeasurement(nowMs));
        requested(); assertPressure(server,false);
        sensor.onSessionRunning(); requested(); assertPressure(server,false);
        read(sensor); requested(); assertPressure(server,true,"0.00");
    } else if (scenario=="running") {
        session.handleButtonPress();
        coordinator.queueTemperatureIfEligible(true,true,temperatureSnapshot());
        assert(outbox.size()==1 && outbox.front().payload.temperature.pressureAvailable);
        assert(outbox.front().payload.temperature.pressureValidForMs==300);
        transport.update(true); assertPressure(server,true,"0.00");
    } else if (scenario=="running-without-pressure") {
        sensor.onSessionRunning(); // no sample since this session transition
        session.handleButtonPress(); coordinator.queueTemperatureIfEligible(true,true,temperatureSnapshot());
        assert(outbox.size()==1 && !outbox.front().payload.temperature.pressureAvailable);
        transport.update(true); assertPressure(server,false);
    } else if (scenario=="queued-rollover") {
        assert(transport.bufferTemperature(20,18,static_cast<uint32_t>(nowMs)));
        nowMs+=301;
        assert(server.sendMeasurement(outbox.front(),static_cast<uint32_t>(nowMs)));
        assertPressure(server,true);
    } else if (scenario=="queued-expiry" || scenario=="retry-expiry") {
        session.handleButtonPress();
        nowMs+=100; // pressure already 100 ms old at capture
        coordinator.queueTemperatureIfEligible(true,true,temperatureSnapshot());
        assert(outbox.front().payload.temperature.pressureValidForMs==200);
        const uint32_t sequence=outbox.front().sequence;
        if (scenario=="retry-expiry") { transport.update(true); assertPressure(server,true,"0.00"); }
        nowMs+=201;
        // Explicit call to the actual serializer tests sub-second expiry without ACK timer interference.
        assert(server.sendMeasurement(outbox.front(),static_cast<uint32_t>(nowMs)));
        assertPressure(server,true);
        assert(outbox.front().sequence==sequence && outbox.front().payload.temperature.pressureAvailable);
    } else if (scenario=="config-change") {
        SensorConfig config=SensorConfig::defaults(); config.sampleIntervalMs=200;
        sensor.applyConfig(config);
        assert(sensor.measurementMaxAgeMs()==600 && !sensor.hasFreshMeasurement(nowMs));
        nowMs+=200; sensor.update();
        unsigned long measured=sensor.lastSuccessfulMeasurementMs();
        assert(sensor.hasFreshMeasurement(measured+600) && !sensor.hasFreshMeasurement(measured+601));
    } else if (scenario=="reinitialize") {
        sensor.begin(); assert(sensor.isAvailable() && !sensor.hasFreshMeasurement(nowMs));
        requested(); assertPressure(server,false);
        Wire.fail=true; sensor.begin();
        assert(!sensor.isAvailable() && !sensor.hasFreshMeasurement(nowMs));
        requested(); assertPressure(server,false);
        Wire.fail=false; sensor.begin(); read(sensor);
        requested(); assertPressure(server,true,"0.00");
    } else assert(false);
}
'''


class PressureFreshnessTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.directory.cleanup)
        directory = Path(cls.directory.name)
        for name, content in STUBS.items():
            path = directory / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content)
        server = (ROOT / "src/network/ServerClient.cpp").read_text()
        sender = server[server.index("bool ServerClient::sendMeasurement("):
                        server.index("bool ServerClient::sendMeasurementState(")]
        coordinator = (ROOT / "src/app/SensorSessionCoordinator.cpp").read_text()
        queue = coordinator[coordinator.index("void SensorSessionCoordinator::queueTemperatureIfEligible("):
                            coordinator.index("void SensorSessionCoordinator::updateMeasurements(")]
        harness = directory / "pressure.cpp"
        harness.write_text(PREFIX + sender + queue + HARNESS)
        cls.executable = directory / "pressure"
        sources = (
            "sensors/PressureSensor.cpp", "sensors/Lwlp5000Driver.cpp",
            "sensors/PressureBubbleDetector.cpp", "sensors/BubbleActivityAggregator.cpp",
            "config/SensorConfig.cpp", "app/MeasurementTransport.cpp",
            "network/MeasurementOutbox.cpp", "network/TemperatureTransmissionPolicy.cpp",
            "session/MeasurementSession.cpp",
        )
        subprocess.run([
            "g++", "-std=c++14", "-Wall", "-Wextra", "-Werror", "-I", str(directory),
            "-I", str(ROOT / "include"), str(harness),
            *(str(ROOT / "src" / source) for source in sources), "-o", str(cls.executable),
        ], check=True)

    def run_scenario(self, name):
        subprocess.run([str(self.executable), name], check=True, timeout=5)

    def test_status_uses_freshness_separately_from_availability(self):
        status = (ROOT / "src/network/ConfigHttpServer.cpp").read_text()
        self.assertIn("pressureAvailable = pressure.isAvailable()", status)
        self.assertIn("pressureReady = pressure.hasFreshMeasurement(millis())", status)
        self.assertIn('if (pressureReady) s += String(pressure.getPressurePa(), 2)', status)


def add_scenario(name):
    def test(self):
        self.run_scenario(name)
    setattr(PressureFreshnessTests, "test_" + name.replace("-", "_"), test)


for scenario in (
    "initialized-idle", "first-read", "zero", "negative", "command-error", "short-read",
    "expiry", "paused", "stop-restart", "running", "running-without-pressure",
    "queued-expiry", "retry-expiry", "config-change", "reinitialize", "rollover",
    "zero-timestamp", "queued-rollover",
):
    add_scenario(scenario)


if __name__ == "__main__":
    unittest.main()
