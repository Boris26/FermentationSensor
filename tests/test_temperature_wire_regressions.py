"""T1-T6 protocol regressions based on the eleven December analysis probes."""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest
from support.temperature_wire_harness import WIRE, STORE
from test_temperature_scheduling import STUBS
ROOT = Path(__file__).resolve().parents[1]
HARNESS = r'''
#include "sensors/TemperatureSensor.h"
#include <string>
#include "control/TemperatureController.h"
#include "network/Log.h"
#include <vector>
class Actuator:public IHeatingActuator{public:void setHeating(bool)override{}};
SerialStub Serial;
uint32_t nowMs=0;
unsigned long millis(){return nowMs;}
namespace wire { Device devices[2];int operations=0,searches=0,conversions=0,reads=0;bool failSearch=false; }
void settle(TemperatureSensor& s){for(int i=0;i<20 && s.isDiscoveryInProgress();i++)s.update();assert(!s.isDiscoveryInProgress());}
void runCycle(TemperatureSensor& s){uint32_t seq=s.completedMeasurement().sequence;for(int i=0;i<20 && s.completedMeasurement().sequence==seq;i++){s.update();nowMs+=250;}assert(s.completedMeasurement().sequence==seq+1);}
void cycle(TemperatureSensor& s){s.refresh();settle(s);runCycle(s);}
void good(TemperatureSensor& s){assert(s.isAmbientLastMeasurementValid());assert(s.isBeerLastMeasurementValid());}

void checkBusySlots(TemperatureSensor& sensor, bool allHigh)
{
    auto& beer = wire::devices[1];
    beer.value = 19;
    beer.forcedHighSlots = allHigh ? 4 : 1;
    const auto previousBeerMs = sensor.getBeerMeasurementMs();
    const auto previousSequence = sensor.completedMeasurement().sequence;
    sensor.refresh();
    sensor.update(); // Ambient Convert T
    nowMs += 750;
    sensor.update(); // Ambient scratchpad, Beer Convert T and first High
    const uint32_t beerStart = nowMs;
    const int reads = wire::reads;
    const int operations = wire::operations;
    assert(beer.convertReadSlots == 1);
    assert(sensor.isConversionInProgress());
    assert(sensor.getBeerMeasurementMs() == previousBeerMs);
    assert(!sensor.getBeerSnapshot().lastError);
    assert(!sensor.requestDiscovery());
    assert(!sensor.resetSensorAssignments());
    sensor.refresh();
    ++nowMs;
    sensor.update();
    assert(wire::operations == operations);

    ++nowMs;
    sensor.update(); // Second slot is Low in the successful case
    assert(beer.convertReadSlots == 2);
    if (allHigh) {
        nowMs += 2;
        sensor.update();
        nowMs += 2;
        sensor.update();
        assert(beer.convertReadSlots == 4);
        assert(std::string(sensor.getBeerSnapshot().lastError) == "CONVERSION_BUSY_NOT_OBSERVED");
        assert(!sensor.isBeerLastMeasurementValid());
        assert(sensor.isBeerSensorConnected()); // Previously seen by ROM/read
    }

    nowMs = beerStart + 749;
    sensor.update();
    assert(sensor.isConversionInProgress());
    assert(wire::reads == reads);
    assert(beer.convertReadSlots == (allHigh ? 4u : 2u));
    assert(sensor.completedMeasurement().sequence == previousSequence);
    ++nowMs;
    assert(sensor.update() == !allHigh);
    assert(sensor.completedMeasurement().ambient.valid);
    assert(sensor.completedMeasurement().beer.valid == !allHigh);
    assert(sensor.isAmbientLastMeasurementValid());
    assert(wire::reads == reads + (allHigh ? 0 : 1));
    assert(sensor.getBeerMeasurementMs() == (allHigh ? previousBeerMs : nowMs));
    if (!allHigh) assert(sensor.getBeerTemperature() == 19);
}

struct Event { LogLevel level; std::string message; };
std::vector<Event> logEvents;

unsigned logCount(LogLevel level, const char* text)
{
    unsigned count=0;
    for(const auto& log:logEvents)
        if(log.level==level && log.message.find(text)!=std::string::npos) ++count;
    return count;
}

void repeatedFailures(TemperatureSensor& sensor, bool crc)
{
    wire::devices[1].corrupt=crc;
    wire::devices[1].failConvert=!crc;
    const auto previous=sensor.getBeerSnapshot().lastValid;
    const auto scans=wire::searches;
    const char* error=crc ? "SCRATCHPAD_CRC_ERROR" : "CONVERSION_BUSY_NOT_OBSERVED";

    cycle(sensor);
    assert(sensor.isBeerSensorConnected() && !sensor.isBeerLastMeasurementValid());
    assert(!sensor.getBeerSnapshot().hasCurrentReachabilityConfirmation());
    assert(wire::searches==scans);
    cycle(sensor);
    sensor.update(); // eligible ROM probe, after the second conversion has released the bus
    auto beer=sensor.getBeerSnapshot();
    assert(wire::searches==scans+1);
    assert(beer.connection==SensorConnectionState::CONNECTED);
    assert(beer.hasCurrentReachabilityConfirmation());
    assert(beer.measurement==(crc ? TemperatureMeasurementState::CRC_ERROR :
                                    TemperatureMeasurementState::CONVERSION_ERROR));
    assert(std::string(beer.lastError)==error);
    assert(beer.lastValid.celsius==previous.celsius && beer.lastValid.atMs==previous.atMs);
    assert(beer.currentTemperature()==DEVICE_DISCONNECTED_C);
    assert(beer.lastConfirmedReachabilityMs>beer.lastValid.atMs && beer.hasReachabilityCheck);
    assert(beer.consecutiveFailures==2 && beer.totalFailures==2);
    assert(beer.consecutiveReachabilityFailures==0 && beer.totalReachabilityFailures==0);
    assert(logCount(LogLevel::WARN,error)==1);
    assert(sensor.isAmbientLastMeasurementValid());

    // A check becomes eligible while a role owns the bus. Defer it until
    // both addressed conversions end, even when the previous errors persist.
    nowMs=beer.lastReachabilityCheckMs+4999;
    sensor.refresh();
    sensor.update();
    assert(sensor.isConversionInProgress());
    ++nowMs;
    const auto checks=wire::searches;
    sensor.update();
    assert(wire::searches==checks);
    runCycle(sensor);
    assert(wire::searches==checks);
    sensor.update();
    assert(wire::searches==checks+1);
    assert(logCount(LogLevel::WARN,error)==1);
    wire::devices[1]=wire::Device{};
    cycle(sensor);
    good(sensor);
    assert(logCount(LogLevel::INFO,"TEMPERATURE_MEASUREMENT_RESTORED role=BEER")==1);
}

void physicalDisconnect(TemperatureSensor& sensor, uint8_t role)
{
    const auto health=[&](){return role==0 ? sensor.getAmbientSnapshot() : sensor.getBeerSnapshot();};
    const auto other=[&](){return role==0 ? sensor.getBeerSnapshot() : sensor.getAmbientSnapshot();};
    const auto checks=wire::searches;
    const auto lastValid=health().lastValid;
    wire::devices[role].present=false;
    cycle(sensor);
    cycle(sensor);
    sensor.update();
    assert(wire::searches==checks+1);
    assert(health().connection==SensorConnectionState::CONNECTED);
    assert(!health().hasCurrentReachabilityConfirmation());
    assert(health().consecutiveReachabilityFailures==1);
    assert(other().hasCurrentMeasurement() && other().connection==SensorConnectionState::CONNECTED);
    assert(sensor.getDetectedDeviceCount()==2); // Initial full enumeration is historical evidence.

    nowMs+=5000;
    sensor.update();
    assert(wire::searches==checks+2);
    assert(health().connection==SensorConnectionState::DISCONNECTED);
    assert(health().consecutiveReachabilityFailures==2 && health().totalReachabilityFailures==2);
    assert(!health().hasCurrentMeasurement() && health().lastValid.atMs==lastValid.atMs);
    assert(logCount(LogLevel::WARN,"SENSOR_UNREACHABLE")==1);

    wire::devices[role].present=true;
    wire::devices[role].value=22;
    nowMs+=5000;
    sensor.update();
    assert(health().connection==SensorConnectionState::CONNECTED);
    assert(!health().hasCurrentMeasurement());
    assert(health().consecutiveReachabilityFailures==0 && health().totalReachabilityFailures==2);
    runCycle(sensor); // The successful probe schedules this cycle.
    good(sensor);
    assert(health().currentTemperature()==22);
    assert(logCount(LogLevel::INFO,"SENSOR_RECONNECTED")==1);
}

void staleSnapshots(TemperatureSensor& sensor)
{
    const auto reading=sensor.getBeerSnapshot().lastValid;
    sensor.setMeasurementMaxAgeMs(10000);
    nowMs=reading.atMs+10000;
    assert(sensor.getBeerSnapshot().measurement==TemperatureMeasurementState::VALID);
    ++nowMs;
    auto beer=sensor.getBeerSnapshot();
    assert(beer.measurement==TemperatureMeasurementState::STALE);
    assert(beer.connection==SensorConnectionState::CONNECTED);
    assert(beer.currentTemperature()==DEVICE_DISCONNECTED_C && beer.lastValid.atMs==reading.atMs);
    sensor.update();
    assert(logCount(LogLevel::WARN,"TEMPERATURE_MEASUREMENT_STALE role=BEER")==1);
    sensor.update();
    assert(logCount(LogLevel::WARN,"TEMPERATURE_MEASUREMENT_STALE role=BEER")==1);

    nowMs=reading.atMs+125001;
    const auto operations=wire::operations;
    beer=sensor.getBeerSnapshot();
    assert(beer.connection==SensorConnectionState::UNKNOWN && beer.hasConfirmedReachability);
    assert(beer.lastConfirmedReachabilityMs==reading.atMs);
    assert(!sensor.isBusScanFresh() && sensor.hasBusScan() && sensor.getDetectedDeviceCount()==2);
    assert(wire::operations==operations);
}

void staleCycle(TemperatureSensor& sensor)
{
    sensor.setMeasurementMaxAgeMs(1000);
    sensor.refresh();
    sensor.update();
    nowMs+=750;
    sensor.update(); // Ambient completes and Beer starts.
    nowMs+=1001;
    assert(!sensor.update());
    assert(!sensor.completedMeasurement().ambient.valid);
    assert(std::string(sensor.completedMeasurement().ambient.error)=="TEMPERATURE_MEASUREMENT_STALE");
    assert(sensor.completedMeasurement().beer.valid);
    assert(sensor.getAmbientSnapshot().lastValid.valid);
    assert(!sensor.getAmbientSnapshot().hasCurrentMeasurement());
}

void heatingReasons(TemperatureSensor& sensor)
{
    Actuator actuator;
    TemperatureController controller(actuator);
    controller.begin();
    auto config=SensorConfig::defaults();
    config.minimumHeatingOffTimeSeconds=0;
    config.minimumHeatingOnTimeSeconds=1000;
    config.temperatureMeasurementMaxAgeMs=10000;
    controller.applyConfig(config);
    controller.setGatewaySession(1,true);
    TemperatureControlState state;
    state.sequence=1;
    state.connectionGeneration=1;
    state.controlEnabled=true;
    state.targetTemperatureValid=true;
    state.targetTemperatureC=25;
    state.receivedAtMs=nowMs;
    assert(controller.setControlState(state));
    const auto valid=sensor.getBeerSnapshot();
    const auto evaluate=[&](const TemperatureSensorSnapshot& beer){
        controller.setBeerTemperature(beer);
        controller.update(nowMs,false,true);
    };
    evaluate(valid);
    assert(controller.isHeatingRequested());

    auto beer=valid;
    beer.measurement=TemperatureMeasurementState::CRC_ERROR;
    evaluate(beer);
    assert(!controller.isHeatingRequested());
    assert(controller.getSafetyReason()==HeatingSafetyReason::BEER_MEASUREMENT_INVALID);
    assert(sensor.isAmbientLastMeasurementValid());

    evaluate(valid);
    assert(controller.isHeatingRequested());
    beer.connection=SensorConnectionState::DISCONNECTED;
    evaluate(beer);
    assert(!controller.isHeatingRequested());
    assert(controller.getSafetyReason()==HeatingSafetyReason::BEER_SENSOR_DISCONNECTED);

    beer={};
    beer.connection=SensorConnectionState::NOT_CONFIGURED;
    evaluate(beer);
    assert(controller.getSafetyReason()==HeatingSafetyReason::BEER_SENSOR_NOT_CONFIGURED);
    assert(!controller.isHeatingRequested());

    sensor.setMeasurementMaxAgeMs(config.temperatureMeasurementMaxAgeMs);
    nowMs=valid.lastValid.atMs+10001;
    evaluate(sensor.getBeerSnapshot());
    assert(controller.getSafetyReason()==HeatingSafetyReason::BEER_MEASUREMENT_STALE);
    assert(!controller.isHeatingRequested());

    // Independent controller check protects against an old input snapshot.
    evaluate(valid);
    assert(controller.getSafetyReason()==HeatingSafetyReason::BEER_MEASUREMENT_STALE);
    assert(!controller.isHeatingRequested());
}

int main(int argc,char** argv){assert(argc==2);std::string mode=argv[1];TemperatureSensorStore store;
 Log::output().sink=[](void*,LogLevel level,const char* component,const char* message){
  if(std::string(component)=="TemperatureSensor")logEvents.push_back({level,message});
 };
 if(mode=="bad-id")store.beer.bytes[7]^=1;
 if(mode=="wrong-family"){store.beer.bytes[0]=0x10;store.beer.bytes[7]=wire::crc(store.beer.bytes,7);}
 if(mode=="duplicate-id")store.beer=store.ambient;
 if(mode=="blank-two")store.hasAmbient=store.hasBeer=false;
 if(mode=="absent-at-boot")wire::devices[1].present=false;
 if(mode=="rollover")nowMs=UINT32_MAX-900;
 TemperatureSensor s(2,store);s.begin();settle(s);cycle(s);
 if(mode=="bad-id"||mode=="wrong-family"||mode=="duplicate-id"){assert(s.getBeerSnapshot().assignmentError);assert(!s.isBeerLastMeasurementValid());assert(wire::conversions==(mode=="duplicate-id"?0:1));return 0;}
 if(mode=="blank-two"){assert(!store.hasAmbient&&!store.hasBeer);assert(!s.areAllSensorsConnected());return 0;}
 if(mode=="absent-at-boot"){
  assert(s.isAmbientLastMeasurementValid());
  assert(!s.isBeerLastMeasurementValid()&&!s.isBeerSensorConnected());
  assert(std::string(s.getBeerSnapshot().lastError)=="CONVERSION_BUSY_NOT_OBSERVED");
  assert(wire::conversions==2&&wire::reads==1); // Ambient supplies both Presence pulses
  wire::devices[1].present=true;cycle(s);good(s);
  assert(s.isBeerSensorConnected());
  return 0;
 }
 good(s);int searches=wire::searches;
 if(mode=="normal-two-sensors"){
  for(const auto& health:{s.getAmbientSnapshot(),s.getBeerSnapshot()}){
   assert(health.connection==SensorConnectionState::CONNECTED);
   assert(health.measurement==TemperatureMeasurementState::VALID && health.currentTemperature()==20);
   assert(health.hasConfirmedReachability && health.lastConfirmedReachabilityMs==health.lastValid.atMs);
   assert(health.totalFailures==0 && health.totalReachabilityFailures==0);
  }
  assert(logCount(LogLevel::INFO,"SENSOR_DETECTED")==2);
  cycle(s);good(s);assert(wire::searches==searches);
 }
 else if(mode=="repeated-conversion-failure"||mode=="repeated-crc")repeatedFailures(s,mode=="repeated-crc");
 else if(mode=="disconnect-ambient"||mode=="disconnect-beer")physicalDisconnect(s,mode=="disconnect-ambient"?0:1);
 else if(mode=="stale-cache")staleSnapshots(s);
 else if(mode=="stale-cycle")staleCycle(s);
 else if(mode=="heating-reasons")heatingReasons(s);
 else if(mode=="explicit-discovery"){auto beer=s.getBeerSensorId();auto ambient=s.getAmbientSensorId();s.refresh();assert(!s.isDiscoveryInProgress()&&wire::searches==searches);s.update();int operations=wire::operations;assert(!s.requestDiscovery());assert(wire::operations==operations);while(s.isConversionInProgress()){nowMs+=250;s.update();}assert(s.requestDiscovery());assert(s.isDiscoveryInProgress());settle(s);assert(wire::searches==searches+3);assert(s.getBeerSensorId().equals(beer)&&s.getAmbientSensorId().equals(ambient));}
 else if(mode=="busy-after-first-high"||mode=="busy-all-high")checkBusySlots(s,mode=="busy-all-high");
 else if(mode=="heating-safety"){Actuator actuator;TemperatureController controller(actuator);controller.begin();auto config=SensorConfig::defaults();config.minimumHeatingOffTimeSeconds=0;config.minimumHeatingOnTimeSeconds=1000;config.temperatureMeasurementMaxAgeMs=10000;controller.applyConfig(config);controller.setGatewaySession(1,true);TemperatureControlState state;state.sequence=1;state.connectionGeneration=1;state.controlEnabled=true;state.targetTemperatureValid=true;state.targetTemperatureC=25;state.receivedAtMs=nowMs;assert(controller.setControlState(state));auto control=[&](){controller.setBeerTemperature(s.getBeerSnapshot());controller.update(nowMs,false,true);};control();assert(controller.isHeatingRequested());wire::devices[1].corrupt=true;cycle(s);control();assert(!controller.isHeatingRequested());wire::devices[1].corrupt=false;cycle(s);control();assert(controller.isHeatingRequested());
  wire::devices[1].failConvert=true;
  s.refresh();s.update();
  nowMs+=750;s.update();
  nowMs+=100;s.update();
  assert(s.isConversionInProgress()); // Bus still reserved, Beer is already invalid
  control();assert(!controller.isHeatingRequested());
  nowMs+=650;s.update();
  wire::devices[1].failConvert=false;cycle(s);control();assert(controller.isHeatingRequested());
  nowMs+=10001;control();assert(!controller.isHeatingRequested());}
 else if(mode=="transient-search"){wire::failSearch=true;cycle(s);good(s);assert(wire::searches==searches);}
 else if(mode=="status-during-conversion"){s.refresh();s.update();int operations=wire::operations;DeviceAddress address;for(int i=0;i<20;i++){s.getDetectedDeviceCount();s.getDetectedAddress(0,address);s.getBeerSnapshot();s.getAmbientSnapshot();s.isBeerSensorConnected();s.areAllSensorsConnected();}assert(wire::operations==operations);assert(!s.resetSensorAssignments());s.refresh();assert(wire::operations==operations);}
 else if(mode=="early-read"||mode=="rollover"){s.refresh();s.update();int reads=wire::reads;nowMs+=749;s.update();assert(wire::reads==reads);nowMs+=1;s.update();assert(wire::reads==reads+1);nowMs+=749;s.update();assert(wire::reads==reads+1);nowMs+=1;s.update();assert(wire::reads==reads+2);good(s);}
 else if(mode=="loss-return"||mode=="single-read-error-return"||mode=="crc"||mode=="conversion-failure"||mode=="stale-scratchpad"||mode=="timeout"||mode=="parasite"||mode=="diagnostic-reason"||mode=="partial-recovery-erasure"){
  if(mode=="loss-return")wire::devices[1].present=false;
  else if(mode=="conversion-failure"||mode=="stale-scratchpad")wire::devices[1].failConvert=true;
  else if(mode=="timeout")wire::devices[1].stuck=true;
  else if(mode=="parasite")wire::devices[1].parasite=true;
  else wire::devices[1].corrupt=true;
  int beforeReads=wire::reads;cycle(s);assert(s.isAmbientLastMeasurementValid());assert(!s.isBeerLastMeasurementValid());assert(s.completedMeasurement().ambient.valid&&!s.completedMeasurement().beer.valid);assert(s.getBeerSnapshot().consecutiveFailures==1);
  if(mode=="timeout"){assert(std::string(s.getBeerSnapshot().lastError)=="CONVERSION_TIMEOUT");assert(wire::reads==beforeReads+1);}
  if(mode=="crc"){assert(std::string(s.getBeerSnapshot().lastError)=="SCRATCHPAD_CRC_ERROR");assert(wire::reads==beforeReads+2);}
  if(mode=="stale-scratchpad")assert(wire::reads==beforeReads+1);
  if(mode=="partial-recovery-erasure"){auto seq=s.completedMeasurement().sequence;s.refresh();assert(s.completedMeasurement().sequence==seq&&s.completedMeasurement().ambient.valid);}
  if(mode=="diagnostic-reason"){wire::devices[1].corrupt=false;wire::devices[1].failConvert=true;cycle(s);assert(std::string(s.getBeerSnapshot().lastError)=="CONVERSION_BUSY_NOT_OBSERVED");assert(logCount(LogLevel::WARN,"CONVERSION_BUSY_NOT_OBSERVED")==1);}
  const auto failureTime=s.getBeerSnapshot().lastFailureMs;const auto totalFailures=s.getBeerSnapshot().totalFailures;wire::devices[1]=wire::Device{};cycle(s);assert(s.getBeerSnapshot().lastFailureMs==failureTime);assert(s.getBeerSnapshot().totalFailures==totalFailures);good(s);assert(logCount(LogLevel::INFO,"TEMPERATURE_MEASUREMENT_RESTORED role=BEER")==1);assert(s.getBeerSnapshot().consecutiveFailures==0);assert(s.getBeerSnapshot().historicalLastError);assert(s.getBeerSnapshot().totalFailures>=1);assert(!s.getBeerSnapshot().lastError);
 }else if(mode=="loss-during-conversion"){s.refresh();s.update();nowMs+=750;s.update();wire::devices[1].present=false;nowMs+=750;s.update();assert(s.completedMeasurement().ambient.valid&&!s.completedMeasurement().beer.valid);assert(s.getBeerSnapshot().measurement==TemperatureMeasurementState::READ_ERROR);assert(std::string(s.getBeerSnapshot().lastError)=="SCRATCHPAD_NO_RESPONSE");wire::devices[1].present=true;cycle(s);good(s);}
 else assert(false);
}
'''
class TemperatureWireRegressions(unittest.TestCase):
 @classmethod
 def setUpClass(cls):
  cls.temp=tempfile.TemporaryDirectory();cls.addClassCleanup(cls.temp.cleanup);p=Path(cls.temp.name)
  stubs=dict(STUBS);stubs['OneWire.h']=WIRE;stubs['storage/TemperatureSensorStore.h']=STORE
  # Only type/constants are used from Dallas: the real bus owner is TemperatureSensor.
  stubs['DallasTemperature.h']='#pragma once\n#include <stdint.h>\nusing DeviceAddress=uint8_t[8];\nconstexpr float DEVICE_DISCONNECTED_C=-127;\n'
  for name,body in stubs.items():
   f=p/name;f.parent.mkdir(parents=True,exist_ok=True);f.write_text(body)
  (p/'main.cpp').write_text(HARNESS);cls.binary=p/'test'
  subprocess.run(['g++','-std=c++14','-Wall','-Wextra','-Werror','-I',str(p),'-I',str(ROOT/'include'),str(p/'main.cpp'),str(ROOT/'src/sensors/TemperatureSensor.cpp'),str(ROOT/'src/control/TemperatureController.cpp'),str(ROOT/'src/config/SensorConfig.cpp'),'-o',str(cls.binary)],check=True)
 def test_status_http_uses_only_passive_temperature_accessors(self):
  # Static HTTP call-site contract complements the runtime passive-getter probe;
  # this does not claim an HTTP socket/handler integration execution.
  source=(ROOT/'src/network/ConfigHttpServer.cpp').read_text()
  body=source.split('String statusJson(',1)[1].split('ConfigHttpServer::',1)[0]
  called=set(re.findall(r'temperature\.(\w+)\(',body))
  allowed={'getAmbientSnapshot','getBeerSnapshot','hasMeasurementAttempted','isLastMeasurementValid','getAmbientSensorId','getBeerSensorId','isAmbientSensorConnected','isBeerSensorConnected','isAmbientLastMeasurementValid','isBeerLastMeasurementValid','getAmbientTemperature','getBeerTemperature','getDetectedDeviceCount','getLastBusScanMs','hasBusScan','isBusScanFresh','isConversionInProgress','getDetectedAddress'}
  self.assertTrue(called)
  self.assertEqual(called-allowed,set())
 def run_scenario(self,name):subprocess.run([str(self.binary),name],check=True,timeout=5)
for scenario in ('normal-two-sensors','repeated-conversion-failure','repeated-crc','disconnect-ambient','disconnect-beer','stale-cache','stale-cycle','heating-reasons','busy-after-first-high','busy-all-high','explicit-discovery','heating-safety','transient-search','early-read','status-during-conversion','partial-recovery-erasure','loss-return','single-read-error-return','absent-at-boot','diagnostic-reason','blank-two','bad-id','duplicate-id','wrong-family','crc','conversion-failure','stale-scratchpad','timeout','parasite','rollover','loss-during-conversion'):
 setattr(TemperatureWireRegressions,'test_'+scenario.replace('-','_'),lambda self,name=scenario:self.run_scenario(name))
