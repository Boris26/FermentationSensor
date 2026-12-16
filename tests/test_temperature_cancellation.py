"""Session cancellation with real async sensor, coordinator, session and outbox."""
import atexit
from functools import lru_cache
from pathlib import Path
import subprocess
import tempfile
import unittest

from test_assignment_reconnect import ARDUINO
from test_temperature_scheduling import STUBS as SENSOR_STUBS

ROOT = Path(__file__).resolve().parents[1]
STUBS = dict(SENSOR_STUBS)
STUBS.update({
    "Arduino.h": ARDUINO.replace("extern unsigned long nowMs;", "extern uint32_t nowMs;") + '\nconstexpr int HEX = 16;\n',
    "sensors/PressureSensor.h": r'''
#pragma once
#include "sensors/BubbleActivityAggregator.h"
class PressureSensor {
public:
    void begin() {} void update() {} void updateAvailability() {} void onSessionRunning() {}
    void onSessionPaused() {} void onSessionStopped() {}
    bool hasFreshMeasurement(unsigned long) const { return false; }
    unsigned long lastSuccessfulMeasurementMs() const { return 0; }
    uint32_t measurementMaxAgeMs() const { return 300; }
    float getPressurePa() const { return 0; }
    uint32_t droppedBubbleActivityWindowCount() const { return 0; }
    uint32_t unobservedBubbleActivityWindowCount() const { return 0; }
    bool hasCompletedBubbleActivityWindow() const { return false; }
    const BubbleActivityWindow& completedBubbleActivityWindow() const {
        static BubbleActivityWindow window={}; return window;
    }
    void acknowledgeCompletedBubbleActivityWindow() {}
};
''',
    "input/MeasurementButton.h": r'''
#pragma once
class MeasurementButton {
public:
    bool pressed=false;
    void begin() {} void update() {}
    bool wasPressed() { bool p=pressed; pressed=false; return p; }
};
''',
    "app/StatusController.h": r'''
#pragma once
#include "session/MeasurementSession.h"
class StatusController { public: void showMeasurementState(MeasurementState) {} };
''',
    "control/TemperatureController.h": r'''
#pragma once
class TemperatureController { public: void clearControlState() {} };
''',
    "network/ServerClient.h": r'''
#pragma once
#include "Arduino.h"
#include "network/MeasurementOutbox.h"
#include "session/MeasurementSession.h"
#include <vector>
struct SentMeasurement { OutboxEntry entry; String requestId, beerId; };
class ServerClient {
public:
    bool _measurementProtocolV2=false;
    String _assignmentId;
    bool measurementProtocolV2() const { return _measurementProtocolV2; }
    const String& assignmentId() const { return _assignmentId; }
    bool takeMeasurementRejection(uint32_t&,String&,String&) { return false; }
    void recordMeasurementRejection(uint32_t,const String&) {}
    uint32_t generation=1;
    uint32_t connectionGeneration() const { return generation; }
    String beerId="A", request, assignment;
    bool assignmentPending=false;
    unsigned stops=0, stopAcks=0, errors=0;
    std::vector<SentMeasurement> sent;
    bool isConnected() const { return true; }
    bool isRegistered() const { return true; }
    const String& finishedBeerId() const { return beerId; }
    bool assignFinishedBeerContext(const String& id,const String& = "") { beerId=id; return true; }
    void clearFinishedBeerContext() { beerId=""; }
    bool takeStopMeasurementRequest() { if (!stops) return false; --stops; return true; }
    bool sendStopMeasurementAck() { ++stopAcks; return true; }
    bool takeMeasurementAssignment(String& id,bool& ack,String* = nullptr) {
        if(!assignmentPending) return false;
        assignmentPending=false; id=assignment; ack=false; return true;
    }
    bool sendAssignMeasurementAck(const String&,const String& = "") { return true; }
    bool takeRegistrationEstablished() { return false; }
    bool sendMeasurementState(MeasurementState) { return true; }
    bool sendTemperatureRequestSupport() { return true; }
    bool takeTemperatureRequest(String& id,String* revision = nullptr) {
        if(request.isEmpty()) return false;
        if(revision) *revision=_assignmentId;
        id=request; request=""; return true;
    }
    void sendTemperatureRequestError(const String&,const char*) { ++errors; }
    bool sendMeasurement(const OutboxEntry& entry,uint32_t,const String& id="") {
        sent.push_back({entry,id,beerId}); return true;
    }
    bool takeMeasurementAcknowledgement(uint32_t&,String* = nullptr) { return false; }
};
''',
})

HARNESS = r'''
#include "sensors/TemperatureSensor.h"
#include "sensors/PressureSensor.h"
#include "app/SensorSessionCoordinator.h"
#include "app/MeasurementTransport.h"
#include "app/StatusController.h"
#include "input/MeasurementButton.h"
#include "network/ServerClient.h"
#include "network/TemperatureTransmissionPolicy.h"
#include "control/TemperatureController.h"
#include <cassert>
#include <climits>
#include <string>
SerialStub Serial;
uint32_t nowMs=0, busStartedAt=0;
int conversions=0, scans=0, reads=0, clearCalls=0;
bool busConverting=false, corruptBeer=false;
float nextBeer=20, convertedBeer=20;
class Sequences:public MeasurementSequenceSource {
public:
    bool fail=false;
    uint32_t value=100;
    bool next(uint32_t& result) override { if(fail) return false; result=++value; return true; }
};
struct Fixture {
    TemperatureSensorStore store;
    TemperatureSensor temperature{2,store};
    PressureSensor pressure;
    MeasurementButton button;
    MeasurementSession session;
    TemperatureTransmissionPolicy policy{0.1f};
    Sequences sequences;
    MeasurementOutbox outbox{5000,sequences};
    ServerClient server;
    MeasurementTransport transport{server,outbox,pressure,sequences};
    StatusController status;
    TemperatureController controller;
    SensorSessionCoordinator coordinator{temperature,pressure,button,session,policy,
        transport,status,server,controller};
    void update() {
        auto time=nowMs;
        coordinator.updateMeasurements(true);
        assert(nowMs==time); // No waits advance the controlled clock.
    }
    void at(uint32_t time) { nowMs=time; update(); }
    void finish() {
        assert(temperature.isConversionInProgress());
        at(busStartedAt+749); assert(temperature.isConversionInProgress());
        at(busStartedAt+750); // ambient result and beer start
        at(busStartedAt+749); assert(temperature.isConversionInProgress());
        at(busStartedAt+750);
        assert(!temperature.isConversionInProgress());
    }
    void boot(uint32_t base) {
        nowMs=base; coordinator.begin(); update(); // one bounded discovery tick
        update(); assert(conversions==1);
        finish(); assert(coordinator.sensorsReady());
    }
    void press() { button.pressed=true; coordinator.updateSessionInput(); }
    void start() { press(); assert(session.isRunning()); }
    void stop() { ++server.stops; coordinator.updateSessionInput(); assert(!session.isActive()); }
    void initial(unsigned long startAt) {
        nowMs=startAt; start(); update(); finish();
        assert(outbox.size()==1 && !temperature.isSessionMeasurementReady());
    }
    void demand() { server.request="independent"; update(); }
    void assertReply() {
        assert(server.errors==0 && server.sent.size()==1);
        assert(server.sent[0].requestId=="independent");
        assert(server.sent[0].entry.payload.temperature.beerTemperature==22);
    }
};
int main(int argc,char** argv) {
    assert(argc==2); std::string scenario=argv[1]; Fixture f;
    // Retain the timing in the existing cancellation scenarios.
    f.temperature.setMeasurementIntervalMs(60000);
    const uint32_t base=scenario=="rollover" ? UINT32_MAX-2000 : 0;
    if(scenario=="boot-health-survives") {
        f.coordinator.begin(); ++f.server.stops; f.update(); f.update();
        assert(conversions==1 && f.temperature.isConversionInProgress());
        f.finish(); assert(f.temperature.isBeerLastMeasurementValid());
        assert(!f.temperature.isSessionMeasurementReady() && f.outbox.empty()); return 0;
    }
    f.boot(base);
    if(scenario=="request-captured-context" || scenario=="request-socket-generation") {
        f.server._measurementProtocolV2=true; f.server._assignmentId="1";
        nextBeer=22; f.demand();
        if(scenario=="request-socket-generation") ++f.server.generation;
        else f.server._assignmentId="2";
        f.finish();
        if(scenario=="request-socket-generation") assert(f.server.sent.empty());
        else {
            f.assertReply();
            assert(std::string(f.server.sent[0].entry.assignmentId)=="1");
            assert(f.server.sent[0].entry.startsNewSegment); // isolated IDLE probe
        }
        return 0;
    }
    if(scenario=="request-keeps-session-marker") {
        f.server._measurementProtocolV2=true; f.server._assignmentId="1";
        nextBeer=22; f.demand(); f.start(); f.finish(); f.assertReply();
        assert(!f.server.sent[0].entry.startsNewSegment); // result in RUNNING
        f.update(); f.finish();
        assert(f.outbox.size()==1 && f.outbox.front().startsNewSegment);
        return 0;
    }
    if(scenario=="support-after-reconnect") {
        f.temperature.setMeasurementIntervalMs(30000);
        f.policy.setSupportIntervalMs(60000);
        f.initial(2000); // First pair enters the outbox at 3500 ms.
        const uint32_t first = f.outbox.front().sequence;
        f.policy.requestCurrentMeasurement();
        f.at(32000); f.finish();
        assert(f.outbox.size()==1 && !f.policy.isCurrentMeasurementRequested());
        // A due support value must still enter the outbox even when an
        // equivalent reconnect snapshot is pending.
        f.policy.requestCurrentMeasurement();
        f.at(62000); f.finish();
        assert(f.outbox.size()==2 && f.outbox.back().sequence!=first);
        assert(f.outbox.back().payload.temperature.beerTemperature==20);
        assert(f.outbox.back().payload.temperature.ambientTemperature==17);
        assert(!f.outbox.back().startsNewSegment);
        f.at(92000); f.finish();
        assert(f.outbox.size()==2); // The successful support enqueue reset the timer.
        return 0;
    }
    if(scenario=="constant-resume-first-pair") {
        f.initial(2000); assert(f.outbox.front().startsNewSegment);
        f.press(); assert(f.session.isPaused()); nowMs+=10;
        f.start(); f.update(); f.finish();
        assert(f.outbox.size()==2 && f.outbox.back().startsNewSegment);
        assert(f.outbox.back().payload.temperature.beerTemperature==20);
        return 0;
    }
    if(scenario=="partial-before-recovery") {
        nowMs=base+6000; corruptBeer=true; f.demand(); f.finish();
        assert(f.server.errors==0 && f.server.sent.size()==1);
        assert(f.server.sent[0].requestId=="independent");
        assert(f.server.sent[0].entry.payload.temperature.ambientTemperature==17);
        assert(f.temperature.completedMeasurement().ambient.valid);
        assert(!f.temperature.completedMeasurement().beer.valid);
        assert(!f.coordinator.sensorsReady());
        corruptBeer=false; f.update(); f.finish();
        assert(f.coordinator.sensorsReady() && f.server.sent.size()==1);
        return 0;
    }
    if(scenario=="expired-request-new-id") {
        nextBeer=22; f.demand();
        nowMs+=5000; f.server.request="replacement"; f.update();
        assert(f.server.errors==1 && f.server.sent.empty());
        f.at(busStartedAt+750); // delayed old request completes
        assert(!f.temperature.isConversionInProgress() && f.server.sent.empty());
        nextBeer=23; f.update(); assert(f.temperature.isOnDemandConversion());
        f.finish();
        assert(f.server.sent.size()==1 && f.server.sent[0].requestId=="replacement");
        assert(f.server.sent[0].entry.payload.temperature.beerTemperature==23);
        return 0;
    }
    if(scenario=="stop-before-start" || scenario=="refresh-health-survives" ||
       scenario=="reset-health-survives") {
        if(scenario=="refresh-health-survives") {
            f.temperature.refresh();
            assert(f.temperature.isBeerLastMeasurementValid()); // recovery preserves completed data
        }
        if(scenario=="reset-health-survives") {
            assert(f.temperature.resetSensorAssignments());
            assert(!f.temperature.isLastMeasurementValid());
            f.update(); // bounded explicit discovery
        }
        f.start(); f.stop(); f.update();
        if(scenario=="stop-before-start") {
            assert(conversions==1 && !f.temperature.isConversionInProgress());
            f.at(base+59999); assert(conversions==1);
            f.at(base+60000); assert(conversions==2);
        } else {
            assert(conversions==2); f.finish();
            assert(f.temperature.isBeerLastMeasurementValid());
        }
        assert(!f.temperature.isSessionMeasurementReady() && f.outbox.empty()); return 0;
    }
    if(scenario=="on-demand-during-stop" || scenario=="ordinary-auto-survives") {
        f.initial(base+2000); nextBeer=22;
        if(scenario=="on-demand-during-stop") {
            nowMs=base+4000; f.demand(); assert(conversions==3 && f.temperature.isOnDemandConversion());
            nowMs+=100; f.stop(); assert(f.server.sent.empty());
            f.finish(); f.assertReply();
            f.update(); assert(f.server.sent.size()==1 && f.outbox.empty());
            f.at(base+61999); assert(conversions==3);
            f.at(base+62000); assert(conversions==4);
        } else {
            f.at(base+62000); assert(conversions==3);
            nowMs+=100; f.stop(); f.finish();
            assert(f.temperature.getBeerTemperature()==22);
            assert(f.temperature.isBeerLastMeasurementValid() && f.outbox.empty());
            f.at(base+121999); assert(conversions==3);
            f.at(base+122000); assert(conversions==4);
        }
        return 0;
    }
    if(scenario=="pending-demand-and-stop") {
        f.start(); f.server.request="independent"; ++f.server.stops; nextBeer=22;
        f.update(); assert(!f.session.isActive() && f.temperature.isOnDemandConversion());
        f.finish(); f.assertReply(); assert(f.outbox.empty()); return 0;
    }
    if(scenario=="initial-during-demand") {
        nextBeer=22; f.demand(); assert(conversions==2 && f.temperature.isOnDemandConversion());
        nowMs+=100; f.start(); f.stop(); f.start();
        f.finish(); f.assertReply();
        assert(f.outbox.empty() && !f.temperature.isSessionMeasurementReady());
        nextBeer=23; f.update(); assert(conversions==3 && !f.temperature.isOnDemandConversion());
        f.finish(); assert(f.outbox.size()==1);
        assert(f.outbox.front().payload.temperature.beerTemperature==23); return 0;
    }
    f.start();
    const uint32_t sessionStart=nowMs;
    if(scenario=="simultaneous") f.server.request="independent";
    f.update(); assert(conversions==2 && !f.temperature.isOnDemandConversion());
    if(scenario=="simultaneous") {
        f.finish(); assert(f.outbox.size()==1 && f.server.sent.empty());
        nextBeer=22; f.update(); assert(conversions==3 && f.temperature.isOnDemandConversion());
        f.finish(); f.assertReply(); assert(f.outbox.size()==1);
        f.at(sessionStart+59999); assert(conversions==3);
        f.at(sessionStart+60000); assert(conversions==4); return 0;
    }
    if(scenario=="stop-after-ready") {
        f.sequences.fail=true; f.finish();
        assert(f.temperature.isSessionMeasurementReady() && f.outbox.empty());
        f.stop(); assert(!f.temperature.isSessionMeasurementReady());
        f.sequences.fail=false; f.update(); f.transport.update(true);
        assert(f.outbox.empty() && f.server.sent.empty());
        nextBeer=22; f.start(); f.update(); f.finish();
        assert(f.outbox.size()==1 && f.outbox.front().payload.temperature.beerTemperature==22);
        return 0;
    }
    if(scenario=="stop-after-buffer") {
        f.finish(); assert(f.outbox.size()==1);
        f.stop(); f.transport.update(true);
        assert(f.outbox.empty() && f.server.sent.empty()); return 0;
    }
    nowMs+=100;
    if(scenario=="pending-demand-during-initial") {
        f.demand(); assert(!f.temperature.isOnDemandConversion()); f.stop();
        f.finish(); assert(f.outbox.empty() && f.server.sent.empty());
        nextBeer=22; f.update(); assert(conversions==3 && f.temperature.isOnDemandConversion());
        f.finish(); f.assertReply(); assert(f.outbox.empty()); return 0;
    }
    if(scenario=="pause-resume") {
        f.press(); assert(f.session.isPaused()); f.finish();
        assert(f.temperature.isSessionMeasurementReady() && f.outbox.empty());
        nowMs+=50; const uint32_t resume=nowMs; nextBeer=22; f.start();
        assert(!f.temperature.isSessionMeasurementReady()); f.update(); f.finish();
        assert(f.outbox.size()==1 && f.outbox.front().payload.temperature.beerTemperature==22);
        f.at(resume+59999); assert(conversions==3);
        f.at(resume+60000); assert(conversions==4); return 0;
    }
    if(scenario=="beer-change") {
        f.server.assignment="B"; f.server.assignmentPending=true; f.update();
        assert(!f.session.isActive() && f.server.beerId=="B");
    } else f.stop();
    assert(f.temperature.isConversionInProgress());
    if(scenario=="repeated-stop") { f.stop(); assert(f.server.stopAcks==2); }
    bool restart=scenario=="restart" || scenario=="beer-change" || scenario=="rollover";
    if(restart) f.start();
    f.finish();
    // Cancellation suppresses publication, but completes both addressed bus transactions.
    assert(!f.temperature.isSessionMeasurementReady() && f.outbox.empty() && reads==4);
    if(restart) {
        const uint32_t restarted=nowMs;
        nextBeer=22; f.update(); assert(conversions==3);
        f.finish(); assert(f.outbox.size()==1);
        assert(f.outbox.front().payload.temperature.beerTemperature==22);
        f.transport.update(true); assert(f.server.sent.size()==1);
        assert(f.server.sent[0].entry.payload.temperature.beerTemperature==22);
        if(scenario=="beer-change") assert(f.server.sent[0].beerId=="B");
        assert(f.sequences.value==101); // No sequence spent on discarded work.
        f.at(restarted+59999); assert(conversions==3);
        f.at(restarted+60000); assert(conversions==4);
    } else {
        f.update(); f.transport.update(true);
        assert(conversions==2 && f.server.sent.empty());
        f.at(sessionStart+59999); assert(conversions==2);
        f.at(sessionStart+60000); assert(conversions==3);
    }
}
'''


@lru_cache(maxsize=1)
def cancellation_binary():
    directory = tempfile.TemporaryDirectory()
    atexit.register(directory.cleanup)
    path = Path(directory.name)
    for name, content in STUBS.items():
        target = path / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(content)
    source = path / 'cancellation.cpp'
    source.write_text(HARNESS)
    binary = path / 'cancellation'
    sources = (
        'sensors/TemperatureSensor.cpp', 'app/SensorSessionCoordinator.cpp',
        'app/MeasurementTransport.cpp', 'network/MeasurementOutbox.cpp',
        'network/TemperatureTransmissionPolicy.cpp', 'session/MeasurementSession.cpp',
    )
    subprocess.run([
        'g++', '-std=c++14', '-Wall', '-Wextra', '-Werror', '-I', str(path),
        '-I', str(ROOT / 'include'), str(source),
        *(str(ROOT / 'src' / name) for name in sources), '-o', str(binary),
    ], check=True)
    return binary


def run_cancellation_scenario(scenario):
    subprocess.run([str(cancellation_binary()), scenario], check=True, timeout=5)


class TemperatureCancellationTests(unittest.TestCase):
    pass


def add_scenario(scenario):
    def test(self):
        run_cancellation_scenario(scenario)
    setattr(TemperatureCancellationTests, 'test_' + scenario.replace('-', '_'), test)


for scenario in (
    'stop-before-start', 'stop-during-initial', 'stop-after-ready', 'stop-after-buffer',
    'on-demand-during-stop', 'pending-demand-and-stop', 'simultaneous', 'repeated-stop',
    'restart', 'beer-change', 'pause-resume', 'ordinary-auto-survives', 'rollover',
    'boot-health-survives', 'refresh-health-survives', 'reset-health-survives',
    'initial-during-demand', 'pending-demand-during-initial',
    'partial-before-recovery', 'expired-request-new-id',
    'request-captured-context', 'request-socket-generation', 'request-keeps-session-marker',
    'constant-resume-first-pair', 'support-after-reconnect',
):
    add_scenario(scenario)


if __name__ == '__main__':
    unittest.main()
