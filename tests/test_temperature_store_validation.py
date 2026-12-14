"""Persisted ROM validation against the actual store implementation."""
from pathlib import Path
import subprocess
import tempfile
import unittest
from test_temperature_scheduling import STUBS, ROOT
HARNESS=r'''
#include "storage/TemperatureSensorStore.h"
#include <cassert>
SerialStub Serial;
TemperatureSensorId id(uint8_t n){TemperatureSensorId r{{0x28,n,0,0,0,0,0,0}};uint8_t c=0;for(int j=0;j<7;j++){uint8_t b=r.bytes[j];for(int i=0;i<8;i++){bool m=(c^b)&1;c>>=1;if(m)c^=0x8c;b>>=1;}}r.bytes[7]=c;return r;}
int main(){FlashStorage flash;TemperatureSensorStore store(flash);store.begin();auto a=id(1),b=id(2),bad=a;bad.bytes[7]^=1;
 assert(!store.saveAmbientSensor(bad));assert(store.saveAmbientSensor(a));assert(!store.saveBeerSensor(a));assert(store.saveBeerSensor(b));assert(!store.saveAmbientSensor(b));
 TemperatureSensorId ra,rb;bool ha=false,hb=false;assert(store.readAssignments(ra,ha,rb,hb));assert(ha&&hb&&ra.equals(a)&&rb.equals(b));
 // Historical invalid ROM survives loading for explicit diagnosis, never learns
 // a replacement merely because validation fails.
 flash.bytes[2+7]^=1;assert(store.readAssignments(ra,ha,rb,hb));assert(ha&&!ra.isValid()&&hb&&rb.equals(b));
 flash.fail=true;assert(!store.readAssignments(ra,ha,rb,hb));assert(!store.saveAmbientSensor(a));assert(!store.clearBeerSensor());
}
'''
class TemperatureStoreValidation(unittest.TestCase):
 def test_invalid_duplicate_and_unreadable_persisted_assignments(self):
  with tempfile.TemporaryDirectory() as temp:
   p=Path(temp);stubs={'Arduino.h':STUBS['Arduino.h'],'network/SerialLogger.h':'#pragma once\n','storage/FlashStorage.h':r'''
#pragma once
#include <cstring>
#include <stdint.h>
#include <stddef.h>
class FlashStorage {public:bool present=false,fail=false;uint8_t bytes[64]={};bool exists(const char*){return present;}bool getBytes(const char*,void* p,size_t n){if(fail)return false;memcpy(p,bytes,n);return true;}bool setBytes(const char*,const void* p,size_t n){if(fail)return false;memcpy(bytes,p,n);present=true;return true;}};
'''}
   for name,body in stubs.items():
    f=p/name;f.parent.mkdir(parents=True,exist_ok=True);f.write_text(body)
   (p/'main.cpp').write_text(HARNESS)
   subprocess.run(['g++','-std=c++14','-Wall','-Wextra','-Werror','-I',str(p),'-I',str(ROOT/'include'),str(p/'main.cpp'),str(ROOT/'src/storage/TemperatureSensorStore.cpp'),'-o',str(p/'test')],check=True)
   subprocess.run([str(p/'test')],check=True,timeout=5)
