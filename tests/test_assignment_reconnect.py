"""Exercise production message parsing, assignment transition and FIFO delivery.

Socket/LED/controller facades isolate the verbatim production methods from radio
hardware. Session, transport, outbox, pressure driver and detectors are real.
"""
from pathlib import Path
import subprocess
import tempfile
import unittest
from test_pressure_freshness import STUBS as PRESSURE_STUBS

ROOT = Path(__file__).resolve().parents[1]
ARDUINO = r'''
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <sstream>
#include <string>
class String {
    std::string value;
public:
    String()=default;
    String(const char* s):value(s) {}
    String(unsigned long n):value(std::to_string(n)) {}
    String(unsigned int n):value(std::to_string(n)) {}
    String(int n):value(std::to_string(n)) {}
    String(float n,int digits) { char s[64]; std::snprintf(s,sizeof(s),"%.*f",digits,n); value=s; }
    size_t length() const { return value.size(); }
    bool isEmpty() const { return value.empty(); }
    void reserve(size_t n) { value.reserve(n); }
    const char* c_str() const { return value.c_str(); }
    char operator[](size_t i) const { return value[i]; }
    int indexOf(const String& key) const { auto p=value.find(key.value); return p==value.npos ? -1 : int(p); }
    bool operator==(const String& s) const { return value==s.value; }
    bool operator!=(const String& s) const { return value!=s.value; }
    String& operator+=(const String& s) { value+=s.value; return *this; }
    String& operator+=(char c) { value+=c; return *this; }
    friend String operator+(String a,const String& b) { a+=b; return a; }
    friend std::ostream& operator<<(std::ostream& out,const String& s) { return out<<s.value; }
};
extern unsigned long nowMs;
inline unsigned long millis() { return nowMs; }
inline void delay(unsigned long n) { nowMs+=n; }
struct SerialStub {
    std::ostringstream text;
    template<class T> void print(const T& value) { text<<value; }
    template<class T> void print(const T& value,int) { print(value); }
    void print(uint8_t value) { text<<unsigned(value); }
    template<class T> void println(const T& value) { print(value); text<<'\n'; }
    template<class T> void println(const T& value,int) { println(value); }
    void println() { text<<'\n'; }
};
extern SerialStub Serial;
'''
SERVER = r'''
#pragma once
#include "Arduino.h"
#include "network/Log.h"
#include "network/MeasurementOutbox.h"
#include "network/BoundedJson.h"
#include <cmath>
#include "session/MeasurementSession.h"
#include "control/TemperatureControlState.h"
#include <vector>
struct DeviceIdentity { String getDeviceId() const { return "device"; } };
struct Frame { std::string beer, payload; };
class ServerClient {
public:
    bool _measurementProtocolV2=false, _hasMeasurementRejection=false;
    String _assignmentId, _pendingAssignmentId, _measurementAcknowledgementAssignmentId;
    String _pendingTemperatureRequestAssignmentId, _measurementRejectionAssignmentId, _measurementRejectionCode;
    uint32_t _measurementRejectionSequence=0, _rejectedMeasurementCount=0, _lastRejectedSequence=0;
    String _lastRejectionCode;
    bool measurementProtocolV2() const { return _measurementProtocolV2; }
    const String& assignmentId() const { return _assignmentId; }
    static bool isSafeAssignmentId(const String&);
    static constexpr size_t MAX_WEBSOCKET_MESSAGE_SIZE = 256;
    DeviceIdentity _deviceIdentity;
    bool _connected=true,_registered=false,_registrationEstablished=false;
    void* _webSocketClient=this;
    String _finishedBeerId,_pendingMeasurementAssignment,_pendingTemperatureRequest,_lastTemperatureRequest;
    bool _hasPendingMeasurementAssignment=false,_assignmentAcknowledgementRequired=false;
    bool _hasMeasurementAcknowledgement=false;
    uint32_t _measurementAcknowledgementSequence=0;
    uint8_t _failedConnectionCycles=0,_pendingStopMeasurementRequests=0;
    bool _hasPendingTemperatureControlState=false,_hasTemperatureControlSequence=false;
    uint32_t _latestTemperatureControlSequence=0, _connectionGeneration=0;
    TemperatureControlState _pendingTemperatureControlState;
    unsigned support=0;
    std::vector<Frame> frames;
    bool isConnected() const { return _connected; }
    bool isRegistered() const { return _registered; }
    const String& finishedBeerId() const;
    bool takeRegistrationEstablished();
    bool takeStopMeasurementRequest();
    bool sendStopMeasurementAck();
    bool takeMeasurementAssignment(String&,bool&,String* = nullptr);
    bool assignFinishedBeerContext(const String&,const String& = "");
    bool sendAssignMeasurementAck(const String&,const String& = "");
    void queueMeasurementAssignment(const String&,bool,const String& = "");
    void clearFinishedBeerContext();
    void handleMessage(const String&);
    void logInvalidMessage(const char*);
    bool _invalidMessageLogged=false;
    unsigned long _lastInvalidMessageMs=0;
    static bool isSafeFinishedBeerId(const String&);
    bool sendMeasurement(const OutboxEntry&,uint32_t,const String& = "");
    bool sendMeasurementState(MeasurementState);
    bool takeMeasurementAcknowledgement(uint32_t&,String* = nullptr);
    bool takeMeasurementRejection(uint32_t&,String&,String&);
    void recordMeasurementRejection(uint32_t,const String&);
    bool sendTemperatureRequestSupport() { ++support; return true; }
    bool sendTextMessage(const String& message,const char*,bool=false) {
        frames.push_back({_finishedBeerId.c_str(),message.c_str()}); return true;
    }
    void sendTemperatureRequestError(const String&,const char*) {}
};
'''
PREFIX = r'''
#include "network/ServerClient.h"
#include "sensors/PressureSensor.h"
#include "app/MeasurementTransport.h"
#include "network/TemperatureTransmissionPolicy.h"
#include <cassert>
SerialStub Serial;
TwoWire Wire;
unsigned long nowMs=0;
bool isCanonicalRequestId(const String&) { return false; } // not exercised here
class Sequences:public MeasurementSequenceSource {
public:
    uint32_t value=100;
    bool next(uint32_t& result) override { result=++value; return true; }
};
class SensorSessionCoordinator {
public:
    MeasurementSession& _session;
    MeasurementTransport& _transport;
    PressureSensor& _pressureSensor;
    ServerClient& _serverClient;
    TemperatureTransmissionPolicy _temperaturePolicy{1};
    struct Button { bool pressed=false; bool wasPressed() { bool p=pressed; pressed=false; return p; } } _button;
    struct Temperature {
        void requestImmediateMeasurement() {}
        void cancelImmediateMeasurementRequest() {}
    } _temperatureSensor;
    struct Controller { unsigned resets=0; void clearControlState() { ++resets; } } _temperatureController;
    struct Status { void showMeasurementState(MeasurementState) {} } _status;
    bool _sessionInitialized=true,_initialMeasurementPending=false,_hasPublishedState=false;
    MeasurementState _lastState=MeasurementState::IDLE,_lastPublishedState=MeasurementState::IDLE;
    SensorSessionCoordinator(MeasurementSession& s,MeasurementTransport& t,PressureSensor& p,ServerClient& c):
        _session(s),_transport(t),_pressureSensor(p),_serverClient(c) {}
    void updateSessionInput();
    void handleRegistrationEstablished();
    void handleStopMeasurementRequests();
    void handleMeasurementAssignments();
    void applyMeasurementAssignment(const String&,const String& = "");
    void resetSessionRuntime(bool);
    bool publishMeasurementState(MeasurementState,bool=false);
};
'''
HARNESS = r'''
unsigned countFrames(const ServerClient& client,const char* token) {
    unsigned count=0;
    for (const auto& frame:client.frames) if(frame.payload.find(token)!=std::string::npos) ++count;
    return count;
}
int main(int argc,char** argv) {
    Log::output().sink = [](void*, LogLevel, const char*, const char* message) { Serial.println(message); };
    assert(argc==2); std::string scenario=argv[1];
    PressureSensor pressure; pressure.begin();
    SensorConfig config=SensorConfig::defaults(); config.eventDiagnosticsEnabled=false;
    config.calibrationMs=200; config.bubbleActivityWindowMs=1000;
    pressure.applyConfig(config);
    MeasurementSession session; session.begin();
    Sequences sequences;
    MeasurementOutbox outbox(5000,sequences);
    ServerClient client;
    MeasurementTransport transport(client,outbox,pressure,sequences);
    SensorSessionCoordinator coordinator(session,transport,pressure,client);
    auto registration=[&](const char* json) {
        client._registered=false;
        client.handleMessage(json);
    };
    if(scenario=="initial-unassigned") {
        registration("{\"type\":\"REGISTER_SENSOR_ACK\"}");
        assert(client._hasPendingMeasurementAssignment);
        coordinator.updateSessionInput();
        assert(client.finishedBeerId().isEmpty() && session.getState()==MeasurementState::IDLE);
        assert(coordinator._temperatureController.resets==0 && client.support==1);
        assert(countFrames(client,"ASSIGN_MEASUREMENT_ACK")==0); return 0;
    }
    registration("{\"type\":\"REGISTER_SENSOR_ACK\",\"beerId\":\"A\"}");
    coordinator.updateSessionInput();
    assert(client.finishedBeerId()=="A" && session.getState()==MeasurementState::IDLE);
    assert(client.support==1 && countFrames(client,"ASSIGN_MEASUREMENT_ACK")==0);
    if(scenario=="initial-assigned") return 0;
    coordinator._button.pressed=true; coordinator.updateSessionInput(); assert(session.isRunning());
    coordinator._temperaturePolicy.recordQueuedMeasurement(20,18);
    assert(!coordinator._temperaturePolicy.shouldSend(20,18));
    assert(transport.bufferTemperature(20,18,nowMs));
    const uint32_t oldSequence=outbox.front().sequence;
    if(scenario=="same-paused") {
        coordinator._button.pressed=true; coordinator.updateSessionInput(); assert(session.isPaused());
    }
    const unsigned resetsBefore=coordinator._temperatureController.resets;
    if(scenario=="same-running" || scenario=="same-paused" || scenario=="identical-assign") {
        const auto state=session.getState();
        const uint32_t value=sequences.value;
        outbox.recordSuccessfulSend(nowMs);
        if(scenario=="identical-assign") {
            for(int i=0;i<3;++i) {
                client.handleMessage("{\"type\":\"ASSIGN_MEASUREMENT\",\"beerId\":\"A\"}");
                coordinator.updateSessionInput();
            }
            assert(countFrames(client,"ASSIGN_MEASUREMENT_ACK")==3);
        } else {
            registration("{\"type\":\"REGISTER_SENSOR_ACK\",\"beerId\":\"A\"}");
            coordinator.updateSessionInput();
            assert(countFrames(client,"ASSIGN_MEASUREMENT_ACK")==0);
        }
        assert(session.getState()==state && outbox.size()==1 && outbox.isRetry());
        assert(outbox.front().sequence==oldSequence && sequences.value==value);
        assert(coordinator._temperatureController.resets==resetsBefore);
        assert(!coordinator._temperaturePolicy.shouldSend(20,18)); return 0;
    }
    if(scenario=="malformed-null" || scenario=="malformed-empty" || scenario=="invalid-id") {
        registration(scenario=="malformed-null" ? "{\"type\":\"REGISTER_SENSOR_ACK\",\"beerId\":null}" :
          scenario=="malformed-empty" ? "{\"type\":\"REGISTER_SENSOR_ACK\",\"beerId\":\"\"}" :
          "{\"type\":\"REGISTER_SENSOR_ACK\",\"beerId\":\"unsafe/id\"}");
        assert(!client.isRegistered() && !client._hasPendingMeasurementAssignment);
        coordinator.updateSessionInput();
        assert(session.isRunning() && client.finishedBeerId()=="A" && outbox.size()==1);
        assert(!client.sendMeasurement(outbox.front(),nowMs)); return 0;
    }
    // Real pressure calibration, then leave completed bubble windows outside the outbox.
    for(int i=0;i<14;++i) { nowMs+=100; pressure.update(); }
    assert(pressure.hasCompletedBubbleActivityWindow());
    if(scenario=="filled-outbox") {
        while(!outbox.full()) assert(transport.bufferTemperature(20,18,nowMs));
    }
    const size_t discarded=outbox.size();
    const uint32_t lastOld=outbox.back().sequence;
    outbox.recordSuccessfulSend(nowMs);
    client.handleMessage(String("{\"type\":\"MEASUREMENT_ACK\",\"sequence\":")+String(oldSequence)+"}");
    assert(client._hasMeasurementAcknowledgement);
    client._hasPendingTemperatureControlState=true;
    if(scenario=="explicit-remove") {
        client.handleMessage("{\"type\":\"STOP_MEASUREMENT\"}");
    } else if(scenario=="registration-without-id") {
        registration("{\"type\":\"REGISTER_SENSOR_ACK\"}");
    } else if(scenario=="explicit-change") {
        client.handleMessage("{\"type\":\"ASSIGN_MEASUREMENT\",\"beerId\":\"B\"}");
    } else {
        // Offline data remains A until registration is reconciled, despite the gateway now owning B.
        client._connected=false; client._registered=false;
        assert(transport.bufferTemperature(21,19,nowMs));
        client._connected=true;
        registration("{\"type\":\"REGISTER_SENSOR_ACK\",\"beerId\":\"B\"}");
    }
    const size_t expectedDiscarded=outbox.size();
    if(scenario!="explicit-remove") {
        assert(client._hasPendingMeasurementAssignment && client.finishedBeerId()=="A");
        const size_t frameCount=client.frames.size();
        assert(!client.sendMeasurement(outbox.front(),nowMs));
        assert(client.frames.size()==frameCount); // no old sequence on the newly assigned socket
    }
    coordinator.updateSessionInput();
    bool removed=scenario=="explicit-remove" || scenario=="registration-without-id";
    assert(client.finishedBeerId()==(removed ? "" : "B"));
    assert(session.getState()==MeasurementState::IDLE && outbox.empty());
    assert(!pressure.hasCompletedBubbleActivityWindow() && !pressure.hasFreshMeasurement(nowMs));
    assert(!client._hasMeasurementAcknowledgement && !client._hasPendingTemperatureControlState);
    assert(coordinator._temperatureController.resets==resetsBefore+1);
    assert(coordinator._temperaturePolicy.shouldSend(20,18));
    assert(sequences.value>=lastOld && discarded>0);
    const std::string log=Serial.text.str();
    assert(log.find("MEASUREMENT_OUTBOX_DISCARDED reason=session_reset count="+
                    std::to_string(expectedDiscarded))!=std::string::npos);
    assert(log.find("BUBBLE_WINDOWS_DISCARDED reason=session_reset completed=")!=std::string::npos);
    assert(countFrames(client,"ASSIGN_MEASUREMENT_ACK")==unsigned(scenario=="explicit-change"));
    if(removed) return 0;
    coordinator._button.pressed=true; coordinator.updateSessionInput();
    assert(session.isRunning());
    assert(transport.bufferTemperature(20,18,nowMs));
    const uint32_t newSequence=outbox.front().sequence;
    assert(newSequence>lastOld);
    client.handleMessage(String("{\"type\":\"MEASUREMENT_ACK\",\"sequence\":")+String(oldSequence)+"}");
    transport.update(true);
    assert(!outbox.empty() && outbox.front().sequence==newSequence);
    for(const auto& frame:client.frames) {
        if(frame.beer=="B" && frame.payload.find("TEMPERATURE_MEASUREMENT")!=std::string::npos) {
            assert(frame.payload.find("\"sequence\":"+std::to_string(newSequence)+",")!=std::string::npos);
        }
    }
    assert(countFrames(client,"TEMPERATURE_MEASUREMENT")==1);
}
'''


class AssignmentReconnectTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.directory.cleanup)
        directory = Path(cls.directory.name)
        stubs = dict(PRESSURE_STUBS, **{"Arduino.h": ARDUINO, "network/ServerClient.h": SERVER})
        for name, content in stubs.items():
            path = directory / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content)
        server = (ROOT / "src/network/ServerClient.cpp").read_text()
        coordinator = (ROOT / "src/app/SensorSessionCoordinator.cpp").read_text()
        def section(source, start, end):
            return source[source.index(start):source.index(end)]
        methods = "".join([
            section(server, "bool ServerClient::takeRegistrationEstablished()", "bool ServerClient::takeTemperatureRequest("),
            section(server, "void ServerClient::clearFinishedBeerContext()", "const GatewayEndpoint& ServerClient::endpoint()"),
            section(server, "void ServerClient::handleMessage(", "bool ServerClient::takeTemperatureControlState("),
            coordinator[coordinator.index("void SensorSessionCoordinator::updateSessionInput()"):],
        ])
        source = directory / "assignment.cpp"
        source.write_text(PREFIX + methods + HARNESS)
        cls.executable = directory / "assignment"
        sources = (
            "sensors/PressureSensor.cpp", "sensors/Lwlp5000Driver.cpp",
            "sensors/PressureBubbleDetector.cpp", "sensors/BubbleActivityAggregator.cpp",
            "config/SensorConfig.cpp", "app/MeasurementTransport.cpp",
            "network/MeasurementOutbox.cpp", "network/TemperatureTransmissionPolicy.cpp",
            "network/BoundedJson.cpp",
            "session/MeasurementSession.cpp",
        )
        subprocess.run([
            "g++", "-std=c++14", "-Wall", "-Wextra", "-Werror", "-I", str(directory),
            "-I", str(ROOT / "include"), str(source),
            *(str(ROOT / "src" / path) for path in sources), "-o", str(cls.executable),
        ], check=True)

    def run_scenario(self, name):
        subprocess.run([str(self.executable), name], check=True, timeout=5)

    def test_assignment_applied_before_temperature_capture(self):
        source = (ROOT / "src/app/SensorSessionCoordinator.cpp").read_text()
        start = source.index("void SensorSessionCoordinator::updateMeasurements(")
        self.assertLess(source.index("handleMeasurementAssignments();", start),
                        source.index("handleTemperatureRequest(sequenceReady);", start))


def add_scenario(name):
    def test(self):
        self.run_scenario(name)
    setattr(AssignmentReconnectTests, "test_" + name.replace("-", "_"), test)


for scenario in (
    "initial-unassigned", "initial-assigned", "same-running", "same-paused",
    "identical-assign", "changed-registration", "registration-without-id", "explicit-remove",
    "explicit-change", "filled-outbox", "outstanding-ack", "offline-A-to-B",
    "malformed-null", "malformed-empty", "invalid-id",
):
    add_scenario(scenario)


if __name__ == "__main__":
    unittest.main()
