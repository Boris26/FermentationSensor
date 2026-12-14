"""Exercise the real scan coordinator with separate native and Arduino queues."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
HEADER = r'''
#pragma once
#include <cstdint>
#include <cstring>
#include <functional>
#include <vector>
using esp_err_t=int;
constexpr int ESP_OK=0,ESP_FAIL=-1,ESP_ERR_INVALID_STATE=1,ESP_ERR_WIFI_STATE=2,ESP_ERR_TIMEOUT=3;
using esp_event_base_t=const char*;
using esp_event_handler_instance_t=void*;
using Handler=void(*)(void*,esp_event_base_t,int32_t,void*);
#define ESP_EVENT_DEFINE_BASE(name) const char* name=#name
extern const char* WIFI_EVENT;
constexpr int WIFI_EVENT_SCAN_DONE=1, ARDUINO_EVENT_WIFI_SCAN_DONE=1,ARDUINO_EVENT_MAX=99;
constexpr int WIFI_SCAN_RUNNING=-1, WIFI_SCAN_FAILED=-2, WIFI_SCAN_TYPE_ACTIVE=1;
using WiFiEvent_t=int;
struct wifi_event_sta_scan_done_t { uint32_t status=0; uint8_t scan_id=0; uint16_t number=0; };
struct WiFiEventInfo_t { wifi_event_sta_scan_done_t wifi_scan_done; };
struct arduino_event_t { int event_id=0; WiFiEventInfo_t event_info; };
struct wifi_ap_record_t { uint8_t bssid[6]{}; uint8_t ssid[33]{}; int8_t rssi=0; uint8_t primary=0; };
struct wifi_scan_config_t { uint8_t* ssid; uint8_t* bssid; uint8_t channel; bool show_hidden; int scan_type; struct { struct { unsigned min,max; } active; unsigned passive; } scan_time; uint8_t home_chan_dwell_time; };
extern uint32_t nowMs; inline unsigned long millis(){ return nowMs; }
struct SerialType { template<typename T> void print(T){} template<typename T> void println(T){} };
extern SerialType Serial;
struct Registration { Handler callback=nullptr; void* context=nullptr; esp_event_base_t base=nullptr; };
extern Registration nativeRegistration, fenceRegistration;
extern std::vector<uint32_t> nativeQueue;
extern std::vector<arduino_event_t> arduinoQueue;
extern std::vector<wifi_ap_record_t> driverRecords, records;
extern bool done, active, blockNativePost, dropArduinoPost;
extern int starts, stops, retrievals, startError, stopError;
extern wifi_scan_config_t lastConfig;
struct WiFiStub {
 std::function<void(int,WiFiEventInfo_t)> callback;
 size_t onEvent(std::function<void(int,WiFiEventInfo_t)> cb) { callback=cb; return 1; }
 void removeEvent(size_t) { callback=nullptr; }
 int16_t scanComplete(){ return done ? static_cast<int16_t>(records.size()) : WIFI_SCAN_FAILED; }
 void scanDelete(){ done=false; records.clear(); }
};
extern WiFiStub WiFi;
struct WiFiScanClass {
 static void _scanDone(){ ++retrievals; records=driverRecords; driverRecords.clear(); done=true; }
 static void* getScanInfoByIndex(int i){ return i>=0 && static_cast<size_t>(i)<records.size() ? &records[i] : nullptr; }
};
inline int esp_event_handler_instance_register(esp_event_base_t base,int,Handler cb,void* context,void** id){
 Registration& r=std::strcmp(base,"wifi")==0 ? nativeRegistration : fenceRegistration;
 r={cb,context,base}; *id=&r; return ESP_OK;
}
inline int esp_event_handler_instance_unregister(esp_event_base_t,int,void*) { return ESP_OK; }
inline int esp_event_post(esp_event_base_t,int,const void* data,size_t,unsigned ticks){
 if(ticks!=0) __builtin_abort();
 if(blockNativePost) return ESP_FAIL;
 nativeQueue.push_back(*static_cast<const uint32_t*>(data)); return ESP_OK;
}
inline int esp_wifi_scan_start(const wifi_scan_config_t* c,bool block){
 if(block) __builtin_abort();
 ++starts; lastConfig=*c; active=startError==ESP_OK; return startError;
}
inline int esp_wifi_scan_stop(){ ++stops; if(stopError==ESP_OK) active=false; return stopError; }
'''
HARNESS = r'''
#include "network/WifiScanSession.h"
#include <cassert>
#include <string>
const char* WIFI_EVENT="wifi";
uint32_t nowMs=100;
SerialType Serial;
Registration nativeRegistration,fenceRegistration;
std::vector<uint32_t> nativeQueue;
std::vector<arduino_event_t> arduinoQueue;
std::vector<wifi_ap_record_t> driverRecords,records;
bool done=false,active=false,blockNativePost=false,dropArduinoPost=false;
int starts=0,stops=0,retrievals=0,startError=0,stopError=0;
wifi_scan_config_t lastConfig{};
WiFiStub WiFi;
esp_err_t postArduinoEvent(arduino_event_t* e){ if(dropArduinoPost) return ESP_FAIL; arduinoQueue.push_back(*e); return ESP_OK; }
void drainNative(){ auto q=nativeQueue; nativeQueue.clear(); for(auto token:q) fenceRegistration.callback(fenceRegistration.context,fenceRegistration.base,0,&token); }
void drainArduino(){ auto q=arduinoQueue; arduinoQueue.clear(); for(auto e:q){ if(e.event_id==ARDUINO_EVENT_WIFI_SCAN_DONE) WiFiScanClass::_scanDone(); WiFi.callback(e.event_id,e.event_info); } }
void pump(){ drainNative(); drainArduino(); }
void complete(bool bridge=true,unsigned status=0){
 active=false; wifi_event_sta_scan_done_t e; e.status=status;
 if(bridge){ arduino_event_t a; a.event_id=ARDUINO_EVENT_WIFI_SCAN_DONE; a.event_info.wifi_scan_done=e; arduinoQueue.push_back(a); }
 nativeRegistration.callback(nativeRegistration.context,nativeRegistration.base,WIFI_EVENT_SCAN_DONE,&e);
}
void start(WifiScanSession& scan){ assert(scan.begin()); assert(scan.start(nowMs,1)==ESP_OK); pump(); scan.update(nowMs); assert(starts==1); }
void finish(WifiScanSession& scan){ scan.update(nowMs); pump(); scan.update(nowMs); }
int main(int argc,char** argv){
 assert(argc==2); std::string test=argv[1]; WifiScanSession scan;
 if(test=="barrier" || test=="barrier-timeout") {
  assert(scan.begin()); blockNativePost=test=="barrier-timeout";
  assert(scan.beginBarrier(nowMs)); assert(scan.busy() && !scan.canConnect());
  if(test=="barrier") { pump(); scan.update(nowMs); assert(scan.barrierReady() && !scan.barrierFailed()); }
  else { nowMs+=2000; scan.update(nowMs); assert(scan.barrierFailed() && !scan.barrierReady()); }
  assert(!scan.busy() && starts==0); return 0;
 }
 if(test=="overflow") nowMs=UINT32_MAX-2000;
 if(test=="foreign-finished"){ done=true; records.resize(3); }
 if(test=="start-error") startError=ESP_ERR_WIFI_STATE;
 start(scan);
 if(test=="start-error"){ assert(scan.ready() && scan.resultStatus()==ESP_ERR_WIFI_STATE); return 0; }
 assert(lastConfig.ssid==nullptr && lastConfig.bssid==nullptr && lastConfig.channel==0 && lastConfig.show_hidden);
 assert(lastConfig.scan_time.active.min==100 && lastConfig.scan_time.active.max==300 && lastConfig.scan_time.passive==360 && lastConfig.home_chan_dwell_time==30);
 driverRecords.resize(300); driverRecords[299].bssid[5]=77;
 if(test=="native-missing" || test=="stop-failure") {
  if(test=="stop-failure") stopError=ESP_FAIL;
  nowMs+=6000; scan.update(nowMs); assert(stops==1);
  nowMs+=2000; scan.update(nowMs); assert(scan.degraded()); assert(scan.canConnect()==(test=="native-missing"));
  assert(scan.start(nowMs,2)!=ESP_OK); return 0;
 }
 if(test=="late-cancelled") { nowMs+=6000; scan.update(nowMs); complete(); finish(scan); assert(scan.ready() && scan.resultStatus()!=ESP_OK && records.empty()); return 0; }
 nowMs+=4000; complete(test!="bridge-missing",test=="native-error" ? 1:0);
 if(test=="delayed-loop") nowMs+=1100;
 if(test=="stale-result") nowMs+=11000;
 scan.update(nowMs);
 if(test=="fence-lost") { dropArduinoPost=true; pump(); nowMs+=2000; scan.update(nowMs); assert(scan.degraded() && scan.canConnect()); return 0; }
 pump(); scan.update(nowMs);
 assert(scan.ready());
 if(test=="native-error" || test=="stale-result") { assert(scan.resultStatus()!=ESP_OK && scan.resultCount()==0); }
 else { assert(scan.resultStatus()==ESP_OK && scan.resultCount()==300 && retrievals==1); wifi_ap_record_t ap; assert(scan.copyResult(299,ap) && ap.bssid[5]==77); assert(!scan.copyResult(300,ap)); }
 scan.release(); assert(!scan.busy() && records.empty());
}
'''

class WifiScanSessionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.temp.cleanup)
        folder = Path(cls.temp.name)
        (folder / "network").mkdir()
        (folder / "core.h").write_text(HEADER)
        for name in ("Arduino.h", "WiFi.h", "esp_event.h", "esp_wifi.h", "network/SerialLogger.h"):
            (folder / name).write_text('#pragma once\n#include "core.h"\n')
        (folder / "probe.cpp").write_text(HARNESS)
        cls.executable = folder / "probe"
        subprocess.run(["g++", "-std=c++14", "-Wall", "-Wextra", "-I", str(folder), "-I", str(ROOT / "include"), str(folder / "probe.cpp"), str(ROOT / "src/network/WifiScanSession.cpp"), "-o", str(cls.executable)], check=True)

    def test_native_and_arduino_queue_lifecycle(self):
        for scenario in ("barrier", "barrier-timeout", "normal", "overflow", "foreign-finished", "start-error", "native-missing", "stop-failure", "late-cancelled", "bridge-missing", "delayed-loop", "stale-result", "native-error", "fence-lost"):
            with self.subTest(scenario=scenario):
                subprocess.run([str(self.executable), scenario], check=True, timeout=5)

if __name__ == "__main__":
    unittest.main()
