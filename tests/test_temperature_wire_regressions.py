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
class Actuator:public IHeatingActuator{public:void setHeating(bool)override{}};
SerialStub Serial;
uint32_t nowMs=0;
unsigned long millis(){return nowMs;}
namespace wire { Device devices[2];int operations=0,searches=0,conversions=0,reads=0;bool failSearch=false; }
void settle(TemperatureSensor& s){for(int i=0;i<20 && s.isDiscoveryInProgress();i++)s.update();assert(!s.isDiscoveryInProgress());}
void cycle(TemperatureSensor& s){uint32_t seq=s.completedMeasurement().sequence;s.refresh();settle(s);for(int i=0;i<20 && s.completedMeasurement().sequence==seq;i++){s.update();nowMs+=250;}assert(s.completedMeasurement().sequence==seq+1);}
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
        assert(sensor.getBeerSnapshot().present); // Previously seen by ROM/read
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

int main(int argc,char** argv){assert(argc==2);std::string mode=argv[1];TemperatureSensorStore store;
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
  assert(!s.isBeerLastMeasurementValid()&&!s.getBeerSnapshot().present);
  assert(std::string(s.getBeerSnapshot().lastError)=="CONVERSION_BUSY_NOT_OBSERVED");
  assert(wire::conversions==2&&wire::reads==1); // Ambient supplies both Presence pulses
  wire::devices[1].present=true;cycle(s);good(s);
  assert(s.getBeerSnapshot().present);
  return 0;
 }
 good(s);int searches=wire::searches;
 if(mode=="explicit-discovery"){auto beer=s.getBeerSensorId();auto ambient=s.getAmbientSensorId();s.refresh();assert(!s.isDiscoveryInProgress()&&wire::searches==searches);s.update();int operations=wire::operations;assert(!s.requestDiscovery());assert(wire::operations==operations);while(s.isConversionInProgress()){nowMs+=250;s.update();}assert(s.requestDiscovery());assert(s.isDiscoveryInProgress());settle(s);assert(wire::searches==searches+3);assert(s.getBeerSensorId().equals(beer)&&s.getAmbientSensorId().equals(ambient));}
 else if(mode=="busy-after-first-high"||mode=="busy-all-high")checkBusySlots(s,mode=="busy-all-high");
 else if(mode=="heating-safety"){Actuator actuator;TemperatureController controller(actuator);controller.begin();auto config=SensorConfig::defaults();config.minimumHeatingOffTimeSeconds=0;config.minimumHeatingOnTimeSeconds=1000;config.temperatureMeasurementMaxAgeMs=10000;controller.applyConfig(config);controller.setGatewaySession(1,true);TemperatureControlState state;state.sequence=1;state.connectionGeneration=1;state.controlEnabled=true;state.targetTemperatureValid=true;state.targetTemperatureC=25;state.receivedAtMs=nowMs;assert(controller.setControlState(state));auto control=[&](){controller.setBeerTemperature(s.getBeerTemperature(),s.isBeerLastMeasurementValid(),s.getBeerMeasurementMs());controller.update(nowMs,false,true);};control();assert(controller.isHeatingRequested());wire::devices[1].corrupt=true;cycle(s);control();assert(!controller.isHeatingRequested());wire::devices[1].corrupt=false;cycle(s);control();assert(controller.isHeatingRequested());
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
  if(mode=="diagnostic-reason"){s.acknowledgeBeerDiagnosticUpdate();wire::devices[1].corrupt=false;wire::devices[1].failConvert=true;cycle(s);assert(s.hasBeerDiagnosticUpdate());assert(std::string(s.getBeerDiagnosticError())=="CONVERSION_BUSY_NOT_OBSERVED");}
  const auto failureTime=s.getBeerSnapshot().lastFailureMs;const auto totalFailures=s.getBeerSnapshot().totalFailures;wire::devices[1]=wire::Device{};s.acknowledgeBeerDiagnosticUpdate();cycle(s);assert(s.getBeerSnapshot().lastFailureMs==failureTime);assert(s.getBeerSnapshot().totalFailures==totalFailures);good(s);assert(s.hasBeerDiagnosticUpdate()&&!s.isBeerDiagnosticFailed());assert(s.getBeerSnapshot().consecutiveFailures==0);assert(s.getBeerSnapshot().historicalLastError);assert(s.getBeerSnapshot().totalFailures>=1);assert(!s.getBeerSnapshot().lastError);
 }else if(mode=="loss-during-conversion"){s.refresh();s.update();nowMs+=750;s.update();wire::devices[1].present=false;nowMs+=750;s.update();assert(s.completedMeasurement().ambient.valid&&!s.completedMeasurement().beer.valid);wire::devices[1].present=true;cycle(s);good(s);}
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
  allowed={'getAmbientSnapshot','getBeerSnapshot','hasMeasurementAttempted','isLastMeasurementValid','getAmbientSensorId','getBeerSensorId','isAmbientSensorConnected','isBeerSensorConnected','isAmbientLastMeasurementValid','isBeerLastMeasurementValid','getAmbientTemperature','getBeerTemperature','getDetectedDeviceCount','getLastBusScanMs','isConversionInProgress','getDetectedAddress'}
  self.assertTrue(called)
  self.assertEqual(called-allowed,set())
 def run_scenario(self,name):subprocess.run([str(self.binary),name],check=True,timeout=5)
for scenario in ('busy-after-first-high','busy-all-high','explicit-discovery','heating-safety','transient-search','early-read','status-during-conversion','partial-recovery-erasure','loss-return','single-read-error-return','absent-at-boot','diagnostic-reason','blank-two','bad-id','duplicate-id','wrong-family','crc','conversion-failure','stale-scratchpad','timeout','parasite','rollover','loss-during-conversion'):
 setattr(TemperatureWireRegressions,'test_'+scenario.replace('-','_'),lambda self,name=scenario:self.run_scenario(name))
