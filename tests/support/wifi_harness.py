"""Pinned-core behavioral adapter: independent native/Arduino event FIFOs.

Production NetworkManager AND WifiScanSession are compiled. Hardware APIs are
modeled; queues are deliberately advanced independently, not real RTOS threads.
"""
from pathlib import Path
import subprocess
import tempfile
from support.gateway_harness import STUBS as GATEWAY_STUBS
ROOT = Path(__file__).resolve().parents[2]
STUBS = {
'Arduino.h': r'''
#pragma once
#include <cstdint>
#include <string>
class String { std::string v; public: String()=default; String(const char* x):v(x){} bool isEmpty()const{return v.empty();} const char* c_str()const{return v.c_str();} };
unsigned long millis();
struct SerialStub { template<class... T> void print(T...){} template<class... T> void println(T...){} };
extern SerialStub Serial;
constexpr int HEX=16;
''',
'esp_event.h':r'''
#pragma once
#include <cstdint>
#include <cstddef>
using esp_err_t=int; using esp_event_base_t=const char*; using esp_event_handler_instance_t=void*;
constexpr int ESP_OK=0,ESP_FAIL=-1,ESP_ERR_TIMEOUT=0x107,ESP_ERR_INVALID_STATE=0x103,ESP_ERR_WIFI_STATE=0x3006;
constexpr int ESP_EVENT_ANY_ID=-1,WIFI_EVENT_SCAN_DONE=1,WIFI_EVENT_STA_CONNECTED=2,WIFI_EVENT_STA_DISCONNECTED=3,IP_EVENT_STA_GOT_IP=4;
extern const char* WIFI_EVENT; extern const char* IP_EVENT;
#define ESP_EVENT_DEFINE_BASE(name) const char* name=#name
using event_cb=void(*)(void*,esp_event_base_t,int32_t,void*);
esp_err_t esp_event_handler_instance_register(esp_event_base_t,int32_t,event_cb,void*,esp_event_handler_instance_t*);
esp_err_t esp_event_handler_instance_unregister(esp_event_base_t,int32_t,esp_event_handler_instance_t);
esp_err_t esp_event_post(esp_event_base_t,int32_t,void*,size_t,unsigned);
''',
'esp_wifi.h':r'''
#pragma once
#include "esp_event.h"
constexpr int WIFI_AUTH_OPEN=0,WIFI_AUTH_WPA2_PSK=3,WIFI_STORAGE_RAM=1,WIFI_SCAN_TYPE_ACTIVE=0;
struct wifi_ap_record_t { uint8_t bssid[6]{}; uint8_t ssid[33]{}; uint8_t primary=1; int8_t rssi=-75; int authmode=WIFI_AUTH_WPA2_PSK; };
struct wifi_event_sta_scan_done_t { uint32_t status=0; uint8_t scan_id=0; };
struct wifi_event_sta_disconnected_t { uint8_t reason=0; };
struct wifi_scan_config_t { uint8_t* ssid; uint8_t* bssid; uint8_t channel; bool show_hidden; int scan_type; struct { struct {uint32_t min,max;} active; uint32_t passive;} scan_time; uint8_t home_chan_dwell_time; };
esp_err_t esp_wifi_scan_start(const wifi_scan_config_t*,bool);
esp_err_t esp_wifi_scan_stop(); esp_err_t esp_wifi_disconnect(); esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t*); esp_err_t esp_wifi_set_storage(int);
''',
'WiFi.h':r'''
#pragma once
#include "Arduino.h"
#include "esp_wifi.h"
#include <functional>
#include <vector>
using wl_status_t=int; using WiFiEvent_t=int;
constexpr int WL_IDLE_STATUS=0, WL_CONNECTED=3,WL_CONNECT_FAILED=4,WL_DISCONNECTED=6,WL_NO_SHIELD=255;
constexpr int WIFI_STA=1,WIFI_ALL_CHANNEL_SCAN=1,WIFI_CONNECT_AP_BY_SIGNAL=1,WIFI_SCAN_FAILED=-2,WIFI_SCAN_RUNNING=-1;
constexpr int ARDUINO_EVENT_WIFI_SCAN_DONE=1,ARDUINO_EVENT_WIFI_STA_CONNECTED=2,ARDUINO_EVENT_WIFI_STA_DISCONNECTED=3,ARDUINO_EVENT_WIFI_STA_GOT_IP=4,ARDUINO_EVENT_MAX=99;
struct WiFiEventInfo_t { wifi_event_sta_scan_done_t wifi_scan_done; };
struct arduino_event_t { int event_id; WiFiEventInfo_t event_info; };
class WiFiScanClass { public: static void _scanDone(); static void* getScanInfoByIndex(int); };
class WiFiClass { public:
 bool mode(int); void persistent(bool); void setAutoReconnect(bool);
 void setScanMethod(int); void setSortMethod(int); int status()const;
 size_t onEvent(std::function<void(WiFiEvent_t,WiFiEventInfo_t)>,int=ARDUINO_EVENT_MAX); void removeEvent(size_t);
 int scanComplete(); void scanDelete();
 int begin(const char*,const char*,int=0,const uint8_t* =nullptr,bool=true);
 struct Address {
    const char* value;
    String toString() const { return value; }
 };
 Address localIP()const{return {"192.0.2.1"};} Address gatewayIP()const{return {"192.0.2.2"};} Address dnsIP()const{return {"192.0.2.2"};}
};
extern WiFiClass WiFi;
'''
}
for name, content in GATEWAY_STUBS.items():
    if name not in ('Arduino.h','network/NetworkManager.h'):
        STUBS[name]=content
HARNESS = r'''
#include "Arduino.h"
#include "WiFi.h"
#include <atomic>
#define private public
#include "network/NetworkManager.h"
#undef private
#include "network/WifiPolicy.h"
#include "app/GatewayConnectionManager.h"
#include "network/GatewayDiscovery.h"
#include "network/ServerClient.h"
#include "network/TemperatureTransmissionPolicy.h"
#include "storage/GatewayEndpointStore.h"
#include <deque>
#include <vector>
#include <cstring>
#include <cassert>
#include <iostream>
#include <algorithm>
SerialStub Serial; WiFiClass WiFi; std::vector<std::string> events;
const char* WIFI_EVENT="wifi"; const char* IP_EVENT="ip";
uint32_t nowMs=100; unsigned long millis(){return nowMs;}
struct Handler { esp_event_base_t base; int id; event_cb cb; void* arg; bool active; };
std::vector<Handler> handlers;
struct Callback { std::function<void(int,WiFiEventInfo_t)> cb; int event; bool active; };
std::vector<Callback> callbacks;
std::deque<std::function<void()>> nativeQueue, arduinoQueue;
std::vector<wifi_ap_record_t> visible,driverResults,coreResults;
bool associated=false,connecting=false,scanning=false,coreDone=false,storageRam=false,persistent=true;
bool dropBridge=false,dropNative=false,dropMarker=false,queueFull=false,failMode=false;
bool autoComplete=true,autoConnect=true,firstRetry=true,staleBeginFailure=false;
int statusValue=WL_DISCONNECTED,scans=0,stops=0,disconnects=0,connectedDisconnects=0,coreRetrievals=0;
int scanError=0,stopError=0,beginError=0,storageError=0,hiddenRetries=0;
int sensorTicks=0; bool failures[256]{}; std::vector<int> attempts; wifi_ap_record_t current{};
void nativeEvent(esp_event_base_t,int,WiFiEventInfo_t={});
void arduinoEvent(arduino_event_t e) {
 if(e.event_id==ARDUINO_EVENT_WIFI_SCAN_DONE) WiFiScanClass::_scanDone();
 if(e.event_id==ARDUINO_EVENT_WIFI_STA_CONNECTED) statusValue=WL_IDLE_STATUS;
 if(e.event_id==ARDUINO_EVENT_WIFI_STA_GOT_IP) statusValue=WL_CONNECTED;
 if(e.event_id==ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
  statusValue=WL_DISCONNECTED;
  if(e.event_info.wifi_scan_done.status!=8 && firstRetry) { firstRetry=false; ++hiddenRetries; connecting=true; }
 }
 for(auto& c:callbacks) if(c.active && (c.event==ARDUINO_EVENT_MAX || c.event==e.event_id)) c.cb(e.event_id,e.event_info);
}
esp_err_t postArduinoEvent(arduino_event_t* e) {
 if(e->event_id==ARDUINO_EVENT_MAX && dropMarker)return ESP_FAIL;
 arduino_event_t copy=*e; arduinoQueue.push_back([copy]{arduinoEvent(copy);}); return ESP_OK;
}
void nativeEvent(esp_event_base_t base,int id,WiFiEventInfo_t info) {
 if(dropNative && id==WIFI_EVENT_SCAN_DONE)return;
 if(!(dropBridge && id==WIFI_EVENT_SCAN_DONE)) {arduino_event_t e{id,info}; postArduinoEvent(&e);}
 wifi_event_sta_disconnected_t disconnected{static_cast<uint8_t>(info.wifi_scan_done.status)};
 for(auto& h:handlers) if(h.active && h.base==base && (h.id==id || h.id==ESP_EVENT_ANY_ID))
  h.cb(h.arg,base,id,id==WIFI_EVENT_STA_DISCONNECTED?static_cast<void*>(&disconnected):static_cast<void*>(&info.wifi_scan_done));
}
void nativePump(){ while(!nativeQueue.empty()){auto f=nativeQueue.front();nativeQueue.pop_front();f();} }
void arduinoPump(){while(!arduinoQueue.empty()){auto f=arduinoQueue.front();arduinoQueue.pop_front();f();}}
void pump(){nativePump();arduinoPump();}
esp_err_t esp_event_handler_instance_register(esp_event_base_t b,int32_t id,event_cb cb,void* a,esp_event_handler_instance_t* out){handlers.push_back({b,id,cb,a,true});*out=reinterpret_cast<void*>(handlers.size());return ESP_OK;}
esp_err_t esp_event_handler_instance_unregister(esp_event_base_t,int32_t,esp_event_handler_instance_t p){handlers.at(reinterpret_cast<size_t>(p)-1).active=false;return ESP_OK;}
esp_err_t esp_event_post(esp_event_base_t base,int32_t id,void* data,size_t n,unsigned ticks){assert(ticks==0 && n==sizeof(uint32_t));if(queueFull)return ESP_ERR_TIMEOUT;uint32_t copy;std::memcpy(&copy,data,n);nativeQueue.push_back([base,id,copy]()mutable{for(auto& h:handlers)if(h.active && h.base==base && h.id==id)h.cb(h.arg,base,id,&copy);});return ESP_OK;}
void completeScan(unsigned status=0){assert(scanning);scanning=false;driverResults=visible;WiFiEventInfo_t info{};info.wifi_scan_done.status=status;nativeQueue.push_back([info]{nativeEvent(WIFI_EVENT,WIFI_EVENT_SCAN_DONE,info);});}
esp_err_t esp_wifi_scan_start(const wifi_scan_config_t* c,bool block){
 assert(!block && !c->ssid && !c->bssid && c->channel==0 && c->show_hidden && c->scan_type==WIFI_SCAN_TYPE_ACTIVE);
 assert(c->scan_time.active.min==100 && c->scan_time.active.max==300 && c->scan_time.passive==360 && c->home_chan_dwell_time==30);
 ++scans; if(scanError)return scanError;if(connecting || scanning)return ESP_ERR_WIFI_STATE;scanning=true;return ESP_OK;
}
esp_err_t esp_wifi_scan_stop(){++stops;if(stopError)return stopError;if(scanning){scanning=false;driverResults=visible;WiFiEventInfo_t info{};info.wifi_scan_done.status=1;nativeQueue.push_back([info]{nativeEvent(WIFI_EVENT,WIFI_EVENT_SCAN_DONE,info);});}return ESP_OK;}
esp_err_t esp_wifi_disconnect(){++disconnects;if(associated)++connectedDisconnects;bool active=associated||connecting;associated=connecting=false;if(active){WiFiEventInfo_t info{};info.wifi_scan_done.status=8;nativeQueue.push_back([info]{nativeEvent(WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,info);});}return ESP_OK;}
esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t* ap){if(!associated)return ESP_FAIL;*ap=current;return ESP_OK;}
esp_err_t esp_wifi_set_storage(int mode){assert(mode==WIFI_STORAGE_RAM);storageRam=!storageError;return storageError;}
bool WiFiClass::mode(int){assert(!::persistent);return !failMode;}
void WiFiClass::persistent(bool p){::persistent=p;} void WiFiClass::setAutoReconnect(bool p){assert(!p);}
void WiFiClass::setScanMethod(int m){assert(m==WIFI_ALL_CHANNEL_SCAN);}void WiFiClass::setSortMethod(int m){assert(m==WIFI_CONNECT_AP_BY_SIGNAL);}
int WiFiClass::status()const{return statusValue;}
size_t WiFiClass::onEvent(std::function<void(int,WiFiEventInfo_t)> cb,int event){callbacks.push_back({cb,event,true});return callbacks.size();}
void WiFiClass::removeEvent(size_t id){callbacks.at(id-1).active=false;}
int WiFiClass::scanComplete(){return coreDone?static_cast<int>(coreResults.size()):WIFI_SCAN_FAILED;}
void WiFiClass::scanDelete(){coreDone=false;coreResults.clear();}
void WiFiScanClass::_scanDone(){++coreRetrievals;coreResults=driverResults;driverResults.clear();coreDone=true;}
void* WiFiScanClass::getScanInfoByIndex(int i){return i>=0 && static_cast<size_t>(i)<coreResults.size()?&coreResults[i]:nullptr;}
void connectAs(const wifi_ap_record_t& ap){current=ap;associated=true;connecting=false;nativeQueue.push_back([]{nativeEvent(WIFI_EVENT,WIFI_EVENT_STA_CONNECTED);});nativeQueue.push_back([]{nativeEvent(IP_EVENT,IP_EVENT_STA_GOT_IP);});}
int WiFiClass::begin(const char*,const char*,int,const uint8_t* bssid,bool){
 assert(!scanning);attempts.push_back(bssid?bssid[5]:0);if(beginError)return beginError;connecting=true;
 if(autoConnect){for(const auto& ap:visible)if((!bssid||std::memcmp(bssid,ap.bssid,6)==0)&&!failures[ap.bssid[5]]){connectAs(ap);break;}}
 return staleBeginFailure?WL_CONNECT_FAILED:statusValue;
}
wifi_ap_record_t ap(int id,int rssi=-75,const char* ssid="brew"){wifi_ap_record_t x{};x.bssid[0]=2;x.bssid[5]=id;std::strncpy(reinterpret_cast<char*>(x.ssid),ssid,32);x.rssi=rssi;return x;}
void step(NetworkManager& n,unsigned delta=100){nowMs+=delta;pump();n.update();++sensorTicks;if(autoComplete&&scanning)completeScan();}
void run(NetworkManager& n,unsigned ms){for(unsigned t=0;t<ms;t+=100)step(n);}
void boot(NetworkManager& n){WifiCredentials c;c.ssid="brew";c.password="password";n.begin(c);run(n,3000);assert(n.isConnected());assert(storageRam);}
void sessionStart(WifiScanSession& s){assert(WiFi.mode(WIFI_STA));assert(s.begin());assert(s.start(nowMs,1)==ESP_OK);pump();s.update(nowMs);assert(scanning);}
'''

def compile_harness(main):
    temporary=tempfile.TemporaryDirectory()
    directory=Path(temporary.name)
    for name,content in STUBS.items():
        path=directory/name;path.parent.mkdir(parents=True,exist_ok=True);path.write_text(content)
    source=directory/'wifi.cpp';source.write_text(HARNESS+main)
    executable=directory/'wifi'
    subprocess.run(['g++','-std=c++14','-Wall','-Wextra','-Werror','-I',str(directory),'-I',str(ROOT/'include'),str(source),str(ROOT/'src/network/NetworkManager.cpp'),str(ROOT/'src/network/WifiScanSession.cpp'),str(ROOT/'src/app/GatewayConnectionManager.cpp'),str(ROOT/'src/network/TemperatureTransmissionPolicy.cpp'),'-o',str(executable)],check=True)
    return temporary,executable
