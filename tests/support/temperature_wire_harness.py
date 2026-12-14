"""Transaction-level OneWire simulator, independent of DallasTemperature shortcuts.

Models selected-ROM commands, busy/ready bits and scratchpad CRC. It cannot model
analog timing/electrical interference; those remain hardware acceptance tests.
"""
WIRE = r'''
#pragma once
#include <cassert>
#include <cstring>
#include <stdint.h>
#include "Arduino.h"
namespace wire {
inline uint8_t crc(const uint8_t* p, uint8_t n) {
 uint8_t c=0; while(n--) {uint8_t b=*p++; for(int i=0;i<8;i++){bool m=(c^b)&1;c>>=1;if(m)c^=0x8c;b>>=1;}} return c;
}
struct Device {
 bool present=true, failConvert=false, corrupt=false, stuck=false, parasite=false;
 float value=20;
 unsigned forcedHighSlots=0, convertReadSlots=0;
};
extern Device devices[2];
extern int operations, searches, conversions, reads;
extern bool failSearch;
inline void rom(uint8_t* p,int i){memset(p,0,8);p[0]=0x28;p[1]=i+1;p[7]=crc(p,7);}
}
class OneWire {
 int selected=-1, searchIndex=0, command=0, byteIndex=0;
 unsigned romBit=0, coupled=0;
 bool complementSlot=false;
 uint32_t started=0; uint8_t scratch[9]={};
 void assertBusAvailable() const {
  assert(command!=0x44 || uint32_t(millis()-started)>=750);
 }
public:
 explicit OneWire(uint8_t){}
 static uint8_t crc8(const uint8_t* p,uint8_t n){return wire::crc(p,n);}
 uint8_t reset(){assertBusAvailable();++wire::operations;selected=-1;command=0;return wire::devices[0].present||wire::devices[1].present;}
 void select(const uint8_t* p){assertBusAvailable();++wire::operations;selected=-1;for(int i=0;i<2;i++){uint8_t id[8];wire::rom(id,i);if(!memcmp(id,p,8))selected=i;}}
 void write(uint8_t c,uint8_t=0){assertBusAvailable();++wire::operations;command=c;
  if(c==0xf0){
   ++wire::searches;romBit=0;coupled=0;complementSlot=false;
   for(int i=0;i<2;++i)if(wire::devices[i].present&&!wire::failSearch)coupled|=1u<<i;
  }
  if(c==0x44){++wire::conversions;started=millis();if(selected>=0)wire::devices[selected].convertReadSlots=0;}
  if(c==0xBE){++wire::reads;byteIndex=0;memset(scratch,0xff,9);
   if(selected>=0 && wire::devices[selected].present){auto& d=wire::devices[selected];int16_t raw=int16_t(d.value*16);scratch[0]=raw;scratch[1]=raw>>8;scratch[2]=75;scratch[3]=70;scratch[4]=0x7f;scratch[5]=0xff;scratch[6]=0;scratch[7]=0x10;scratch[8]=wire::crc(scratch,8);if(d.corrupt)scratch[8]^=1;}
  }
 }
 uint8_t read_bit(){
  ++wire::operations;
  if(command==0xf0){
   assert(romBit<64);uint8_t result=1;
   for(int i=0;i<2;++i)if(coupled&(1u<<i)){
    uint8_t id[8];wire::rom(id,i);
    result &= ((id[romBit/8]>>(romBit%8))&1)^complementSlot;
   }
   complementSlot=!complementSlot;
   return result;
  }
  if(selected<0)return 1;
  auto& d=wire::devices[selected];
  if(command==0x44){
   ++d.convertReadSlots;
   if(!d.present||d.failConvert||d.convertReadSlots<=d.forcedHighSlots)return 1;
   return !d.stuck && uint32_t(millis()-started)>=750;
  }
  return command!=0xb4 || !d.present || !d.parasite;
 }
 void write_bit(uint8_t selectedBit){
  assertBusAvailable();assert(command==0xf0&&romBit<64&&!complementSlot);++wire::operations;
  for(int i=0;i<2;++i){
   uint8_t id[8];wire::rom(id,i);
   if(((id[romBit/8]>>(romBit%8))&1)!=selectedBit)coupled&=~(1u<<i);
  }
  ++romBit;
 }
 uint8_t read(){++wire::operations;assert(command==0xbe && byteIndex<9);return scratch[byteIndex++];}
 void reset_search(){assertBusAvailable();++wire::operations;searchIndex=0;}
 bool search(uint8_t* p){assertBusAvailable();++wire::operations;++wire::searches;if(wire::failSearch)return false;while(searchIndex<2){int i=searchIndex++;if(wire::devices[i].present){wire::rom(p,i);return true;}}return false;}
};
'''
STORE = r'''
#pragma once
#include "sensors/TemperatureSensorId.h"
#include "OneWire.h"
class TemperatureSensorStore {
public:
 TemperatureSensorId ambient,beer;bool hasAmbient=true,hasBeer=true,readable=true;
 TemperatureSensorStore(){wire::rom(ambient.bytes,0);wire::rom(beer.bytes,1);}
 bool readAssignments(TemperatureSensorId& a,bool& ha,TemperatureSensorId& b,bool& hb){a=ambient;b=beer;ha=hasAmbient;hb=hasBeer;return readable;}
 bool saveAmbientSensor(const TemperatureSensorId& id){ambient=id;hasAmbient=true;return true;}
 bool saveBeerSensor(const TemperatureSensorId& id){beer=id;hasBeer=true;return true;}
 bool clearAmbientSensor(){hasAmbient=false;ambient={};return true;}
 bool clearBeerSensor(){hasBeer=false;beer={};return true;}
};
'''
