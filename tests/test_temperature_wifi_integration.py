"""Actual WiFi state machines and temperature owner interleaved in one loop.

This models event delays, not FreeRTOS jitter or electrical OneWire timing.
"""
from pathlib import Path
import subprocess
import tempfile
import unittest
from support.wifi_harness import STUBS, HARNESS, ROOT
from support.temperature_wire_harness import WIRE, STORE
MAIN=r'''
#include "sensors/TemperatureSensor.h"
namespace wire { Device devices[2];int operations=0,searches=0,conversions=0,reads=0;bool failSearch=false; }
int main(){
 visible={ap(1,-80),ap(2,-40)};
 NetworkManager network;WifiCredentials credentials;credentials.ssid="brew";credentials.password="password";network.begin(credentials);
 TemperatureSensorStore store;TemperatureSensor temperature(2,store);temperature.begin();
 unsigned updates=0, completed=0;uint32_t previous=0;
 // A scan event is deliberately withheld for 25s, then normal network events
 // resume. Temperature updates and cached status requests continue every50ms.
 autoComplete=false;
 for(unsigned elapsed=0;elapsed<70000;elapsed+=50){
  nowMs+=50;pump();network.update();temperature.update();++updates;
  if(temperature.completedMeasurement().sequence!=previous){previous=temperature.completedMeasurement().sequence;++completed;assert(temperature.isBeerLastMeasurementValid());}
  int before=wire::operations;temperature.getBeerSnapshot();temperature.getDetectedDeviceCount();assert(wire::operations==before);
  if(elapsed==25000)autoComplete=true;
  if(autoComplete&&scanning)completeScan();
 }
 assert(updates==1400&&completed>=2);assert(network.isConnected());assert(wire::searches==3);
}
'''
class TemperatureWifiIntegration(unittest.TestCase):
 def test_scan_timeout_and_reconnect_preserve_temperature_progress(self):
  with tempfile.TemporaryDirectory() as temp:
   p=Path(temp);stubs=dict(STUBS);stubs['OneWire.h']=WIRE;stubs['storage/TemperatureSensorStore.h']=STORE
   stubs['DallasTemperature.h']='#pragma once\n#include <stdint.h>\nusing DeviceAddress=uint8_t[8];\nconstexpr float DEVICE_DISCONNECTED_C=-127;\n'
   for name,body in stubs.items():
    f=p/name;f.parent.mkdir(parents=True,exist_ok=True);f.write_text(body)
   (p/'main.cpp').write_text(HARNESS+MAIN)
   sources=['network/NetworkManager.cpp','network/WifiScanSession.cpp','app/GatewayConnectionManager.cpp','network/TemperatureTransmissionPolicy.cpp','sensors/TemperatureSensor.cpp']
   subprocess.run(['g++','-std=c++14','-Wall','-Wextra','-Werror','-I',str(p),'-I',str(ROOT/'include'),str(p/'main.cpp'),*[str(ROOT/'src'/s) for s in sources],'-o',str(p/'test')],check=True)
   subprocess.run([str(p/'test')],check=True,timeout=10)
