"""Execute the actual firmware protocol, FIFO and pressure lifecycle together."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from test_assignment_reconnect import ARDUINO, SERVER, PREFIX, PRESSURE_STUBS

ROOT = Path(__file__).resolve().parents[1]
HARNESS = r'''
void advance(PressureSensor& sensor, unsigned long end) {
    while (nowMs < end) { nowMs += 100; sensor.update(); }
}
int main(int argc, char** argv) {
    assert(argc==2); std::string mode=argv[1];
    Log::output().sink=[](void*,LogLevel,const char*,const char* text) { Serial.println(text); };
    if(mode=="support-value") {
        TemperatureTransmissionPolicy policy(1);
        policy.recordQueuedMeasurement(20,18,0);
        assert(!policy.shouldSend(20,18,17999999));
        assert(policy.shouldSend(20,18,18000000));
        policy.recordQueuedMeasurement(20,18,18000000);
        assert(!policy.shouldSend(20,18,18000001));

        policy.setSupportIntervalMs(120000);
        const uint32_t start=UINT32_MAX-50000U;
        policy.recordQueuedMeasurement(20,18,start);
        assert(!policy.shouldSend(20,18,start+119999U));
        assert(policy.shouldSend(20,18,start+120000U));
        assert(policy.shouldSend(20,18,start+120001U)); // failed enqueue keeps it due
        return 0;
    }
    if(mode=="pulse-boundaries") {
        PressureBubbleConfig c={500,0.5f,5,0.4f,100,1000,500,0.001f};
        PressureBubbleDetector detector(c); detector.onRunning(0);
        for(unsigned long t=0;t<=500;t+=100) detector.processSample(t,10);
        assert(detector.isCalibrated());
        detector.processSample(600,12); detector.processSample(1700,12);
        detector.processSample(2200,12); detector.processSample(2400,10);
        assert(detector.totalBubbleCount()==0); // overlong pulse tail cannot count
        detector.processSample(2500,12); detector.onInvalidSample(2600);
        detector.processSample(2800,10); assert(detector.totalBubbleCount()==0);
        detector.processSample(2900,12); detector.onPaused(3000); detector.onRunning(4000);
        detector.processSample(4100,12); detector.processSample(4300,10);
        assert(detector.totalBubbleCount()==0);
        detector.processSample(4400,12); assert(detector.processSample(4600,10));
        assert(detector.totalBubbleCount()==1); return 0;
    }
    if(mode=="segment-retention") {
        BubbleActivityAggregator a(1000); a.start(0);
        a.update(1000); // unobserved window must not consume marker
        a.recordPressureDelta(0); a.update(2000);
        assert(a.completedWindow().startsNewSegment);
        a.acknowledgeCompletedWindow();
        for(unsigned long t=3000;t<=10000;t+=1000) { a.recordPressureDelta(0); a.update(t); }
        assert(a.completedWindowCount()==8 && !a.completedWindow().startsNewSegment);
        a.pause(10000); a.resume(11000); a.recordPressureDelta(0); a.update(12000);
        assert(a.droppedWindowCount()==1 && !a.completedWindow().startsNewSegment);
        for(int i=0;i<8;++i) a.acknowledgeCompletedWindow();
        a.recordPressureDelta(0); a.update(13000);
        assert(a.completedWindow().startsNewSegment); return 0;
    }
    PressureSensor pressure;
    SensorConfig config=SensorConfig::defaults(); config.calibrationMs=500; config.bubbleActivityWindowMs=1000;
    pressure.applyConfig(config);
    if(mode=="boot-recovery") {
        Wire.fail=true; pressure.begin(); pressure.onSessionRunning();
        nowMs=999; pressure.updateAvailability(); assert(!pressure.isAvailable());
        nowMs=1000; pressure.updateAvailability(); assert(!pressure.isAvailable());
        Wire.fail=false; nowMs=2999; pressure.updateAvailability(); assert(!pressure.isAvailable());
        nowMs=3000; pressure.updateAvailability(); assert(pressure.isAvailable());
        advance(pressure,6000); assert(pressure.hasFreshMeasurement(nowMs));
        assert(pressure.hasCompletedBubbleActivityWindow()); return 0;
    }
    pressure.begin(); pressure.onSessionRunning();
    if(mode=="empty-calibration") {
        Wire.fail=true; advance(pressure,1500); Wire.fail=false;
        advance(pressure,1800); assert(!pressure.hasCompletedBubbleActivityWindow());
        advance(pressure,4000); assert(pressure.hasFreshMeasurement(nowMs));
        assert(pressure.hasCompletedBubbleActivityWindow()); return 0;
    }
    if(mode=="repeated-resume") {
        config.calibrationMs=5000; pressure.applyConfig(config); pressure.onSessionRunning();
        advance(pressure,7000);
        for(int i=0;i<12;++i) {
            while(pressure.hasCompletedBubbleActivityWindow()) pressure.acknowledgeCompletedBubbleActivityWindow();
            pressure.onSessionPaused(); nowMs+=30000; pressure.onSessionRunning();
            advance(pressure,nowMs+1200);
            assert(pressure.hasCompletedBubbleActivityWindow());
            assert(pressure.completedBubbleActivityWindow().startsNewSegment);
            assert(pressure.completedBubbleActivityWindow().bubbleCount==0);
        }
        return 0;
    }
    Sequences sequences; MeasurementOutbox outbox(5000,sequences);
    if(mode=="window-validation") {
        const char* error=nullptr;
        config.bubbleActivityWindowMs=500; assert(!config.validate(error));
        config.bubbleActivityWindowMs=1500; assert(!config.validate(error));
        config.bubbleActivityWindowMs=1000; assert(config.validate(error));
        BubbleActivityWindow w; w.pressureSampleCount=1; w.durationMs=500;
        assert(!outbox.enqueueBubbleActivity(w)); assert(outbox.empty()); return 0;
    }
    MeasurementSession session; session.begin(); ServerClient client;
    MeasurementTransport transport(client,outbox,pressure,sequences);
    SensorSessionCoordinator coordinator(session,transport,pressure,client);
    client.handleMessage("{\"type\":\"REGISTER_SENSOR_ACK\",\"measurementProtocol\":2,\"beerId\":\"A\",\"assignmentId\":\"1\"}");
    coordinator.updateSessionInput();
    assert(client.assignmentId()=="1" && client.measurementProtocolV2());
    coordinator._button.pressed=true; coordinator.updateSessionInput();
    advance(pressure,200);
    assert(transport.bufferTemperature(20,18,nowMs,true));
    const uint32_t first=outbox.front().sequence;
    if(mode=="same-beer-new-revision") {
        client.handleMessage("{\"type\":\"ASSIGN_MEASUREMENT\",\"beerId\":\"A\",\"assignmentId\":\"2\"}");
        coordinator.updateSessionInput();
        assert(outbox.empty() && session.getState()==MeasurementState::IDLE);
        assert(client.assignmentId()=="2");
        assert(client.frames.back().payload.find("\"assignmentId\":\"2\"")!=std::string::npos); return 0;
    }
    if(mode=="bounded-wire") {
        OutboxEntry entry=outbox.front(); entry.sequence=UINT32_MAX;
        std::strcpy(entry.assignmentId,"9223372036854775807");
        entry.payload.temperature.beerTemperature=-55; entry.payload.temperature.ambientTemperature=-55;
        entry.payload.temperature.pressurePa=-500;
        assert(client.sendMeasurement(entry,nowMs,"12345678-1234-1234-1234-123456789abc"));
        assert(client.frames.back().payload.size()<=512);
        assert(client.frames.back().payload.size()>256); return 0;
    }
    transport.update(true); const std::string firstWire=client.frames.back().payload;
    assert(firstWire.find("\"pressurePa\":0.00")!=std::string::npos);
    assert(firstWire.find("\"assignmentId\":\"1\"")!=std::string::npos);
    assert(firstWire.find("\"startsNewSegment\":true")!=std::string::npos);
    nowMs+=5100; transport.update(true);
    const std::string retry=client.frames.back().payload;
    assert(retry.find("\"pressurePa\":0.00")!=std::string::npos);
    assert(retry.find("\"measurementAgeSeconds\":5")!=std::string::npos);
    const String seq=String(first);
    client.handleMessage(String("{\"type\":\"MEASUREMENT_ACK\",\"sequence\":")+seq+",\"assignmentId\":\"2\"}");
    transport.update(true); assert(outbox.front().sequence==first);
    client.handleMessage(String("{\"type\":\"MEASUREMENT_REJECTED\",\"sequence\":")+seq+",\"assignmentId\":\"2\",\"code\":\"SEQUENCE_CONFLICT\",\"retryable\":false}");
    transport.update(true); assert(outbox.front().sequence==first);
    assert(transport.bufferTemperature(21,19,nowMs));
    if(mode=="terminal-reject") {
        client.handleMessage(String("{\"type\":\"MEASUREMENT_REJECTED\",\"sequence\":")+seq+",\"assignmentId\":\"1\",\"code\":\"SEQUENCE_CONFLICT\",\"retryable\":true}");
        transport.update(true); assert(outbox.front().sequence==first);
        client.handleMessage(String("{\"type\":\"MEASUREMENT_REJECTED\",\"sequence\":")+seq+",\"assignmentId\":\"1\",\"code\":\"SEQUENCE_CONFLICT\",\"retryable\":false}");
        transport.update(true); assert(outbox.size()==1 && outbox.front().sequence!=first);
        assert(client._rejectedMeasurementCount==1 && client._lastRejectedSequence==first);
        assert(client._lastRejectionCode=="SEQUENCE_CONFLICT"); return 0;
    }
    client.handleMessage(String("{\"type\":\"MEASUREMENT_ACK\",\"sequence\":")+seq+",\"assignmentId\":\"1\"}");
    transport.update(true); assert(outbox.size()==1 && outbox.front().sequence!=first);
    client._measurementProtocolV2=false;
    assert(client.sendMeasurement(outbox.front(),nowMs));
    assert(client.frames.back().payload.find("assignmentId")==std::string::npos);
    assert(client.frames.back().payload.find("startsNewSegment")==std::string::npos);
}
'''


class PipelineIntegrityTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory=tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.directory.cleanup)
        directory=Path(cls.directory.name)
        stubs=dict(PRESSURE_STUBS, **{"Arduino.h": ARDUINO, "network/ServerClient.h": SERVER.replace('return "device";', 'return "12345678-1234-1234-1234-123456789abc";')})
        for name, body in stubs.items():
            path=directory/name; path.parent.mkdir(parents=True,exist_ok=True); path.write_text(body)
        server=(ROOT/"src/network/ServerClient.cpp").read_text()
        coordinator=(ROOT/"src/app/SensorSessionCoordinator.cpp").read_text()
        def part(source,start,end): return source[source.index(start):source.index(end)]
        methods=(part(server,"bool ServerClient::takeRegistrationEstablished()","bool ServerClient::takeTemperatureRequest(")+
                 part(server,"void ServerClient::clearFinishedBeerContext()","const GatewayEndpoint& ServerClient::endpoint()")+
                 part(server,"void ServerClient::handleMessage(","bool ServerClient::takeTemperatureControlState(")+
                 coordinator[coordinator.index("void SensorSessionCoordinator::updateSessionInput()"):])
        source=directory/"integrity.cpp"
        source.write_text('#include <cstring>\n'+PREFIX+methods+HARNESS)
        cls.executable=directory/"integrity"
        sources=("sensors/PressureSensor.cpp","sensors/Lwlp5000Driver.cpp","sensors/PressureBubbleDetector.cpp",
                 "sensors/BubbleActivityAggregator.cpp","config/SensorConfig.cpp","app/MeasurementTransport.cpp",
                 "network/MeasurementOutbox.cpp","network/TemperatureTransmissionPolicy.cpp","network/BoundedJson.cpp",
                 "session/MeasurementSession.cpp")
        subprocess.run(["g++","-std=c++14","-Wall","-Wextra","-Werror","-I",str(directory),"-I",str(ROOT/"include"),str(source),
                        *(str(ROOT/"src"/name) for name in sources),"-o",str(cls.executable)],check=True)

    def run_scenario(self, name):
        subprocess.run([str(self.executable),name],check=True,timeout=5)


for _scenario in ("support-value","pulse-boundaries","segment-retention","boot-recovery","empty-calibration",
                  "repeated-resume","window-validation","same-beer-new-revision","bounded-wire","terminal-reject","replay-ack"):
    setattr(PipelineIntegrityTests,"test_"+_scenario.replace("-","_"),lambda self,name=_scenario:self.run_scenario(name))
