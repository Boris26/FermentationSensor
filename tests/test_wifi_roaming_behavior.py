"""Exercise production WLAN + scan + gateway state machines with queued core events."""
import subprocess
import unittest
from support.wifi_harness import compile_harness

MAIN=r'''
int main(int argc,char** argv){assert(argc==2);std::string scenario=argv[1];persistent=false;
 if(scenario.find("scan-")==0){
  WifiScanSession s;visible={ap(1),ap(2,-40)};autoComplete=false;
  if(scenario=="scan-foreign-finished"){coreDone=true;coreResults=visible;}
  if(scenario=="scan-counter-wrap") { s._nativeSequence.store(UINT32_MAX); s._arduinoSequence.store(UINT32_MAX); dropBridge=true; }
  sessionStart(s);
  if(scenario=="scan-missing-bridge"||scenario=="scan-counter-wrap"){dropBridge=true;completeScan();pump();s.update(nowMs);pump();s.update(nowMs);assert(s.ready()&&s.resultCount()==2&&coreRetrievals==1);s.release();assert(s.start(nowMs,2)==ESP_OK);}
  else if(scenario=="scan-native-missing"||scenario=="scan-late-native"){dropNative=true;nowMs+=6000;s.update(nowMs);pump();nowMs+=2000;s.update(nowMs);assert(s.degraded()&&s.canConnect());if(scenario=="scan-late-native"){dropNative=false;nativeEvent(WIFI_EVENT,WIFI_EVENT_SCAN_DONE);pump();s.update(nowMs);pump();s.update(nowMs);assert(!s.degraded()&&!s.busy()&&s.start(nowMs,2)==ESP_OK);}}
  else if(scenario=="scan-stop-fails"){stopError=ESP_FAIL;nowMs+=6000;s.update(nowMs);nowMs+=2000;s.update(nowMs);assert(s.degraded()&&!s.canConnect());}
  else if(scenario=="scan-fence-fails"||scenario=="scan-late-fence"){completeScan();pump();queueFull=true;s.update(nowMs);nowMs+=2000;s.update(nowMs);assert(s.degraded());if(scenario=="scan-late-fence"){queueFull=false;s.update(nowMs);pump();s.update(nowMs);assert(!s.degraded()&&!s.busy()&&s.start(nowMs,2)==ESP_OK);}}
  else if(scenario=="scan-delayed-arduino"){completeScan();nativePump();s.update(nowMs);nativePump();assert(!s.ready());arduinoPump();s.update(nowMs);assert(s.ready()&&s.resultCount()==2);}
  else if(scenario=="scan-before-deadline-delayed-loop"){nowMs+=4000;completeScan();pump();nowMs+=2000;s.update(nowMs);pump();s.update(nowMs);assert(s.ready()&&s.resultCount()==2);}
  else if(scenario=="scan-cancel-late"){s.cancel(nowMs);pump();s.update(nowMs);pump();s.update(nowMs);assert(s.ready()&&s.resultStatus()!=ESP_OK&&s.resultCount()==0);}
  else if(scenario=="scan-many"){for(int i=0;i<300;++i)visible.push_back(ap(i%255));visible.back().rssi=-20;completeScan();pump();s.update(nowMs);pump();s.update(nowMs);wifi_ap_record_t record{};assert(s.copyResult(301,record)&&record.rssi==-20);assert(!s.copyResult(302,record));}
  else if(scenario=="scan-progress"){for(int i=0;i<1000;++i){++nowMs;auto before=nowMs;s.update(nowMs);assert(nowMs==before&&scans==1);++sensorTicks;}assert(sensorTicks==1000);}
  else if(scenario=="scan-error-status"){completeScan(1);pump();s.update(nowMs);pump();s.update(nowMs);assert(s.ready()&&s.resultStatus()!=ESP_OK);}
  else if(scenario=="scan-foreign-finished"){completeScan();pump();s.update(nowMs);pump();s.update(nowMs);assert(s.ready()&&s.resultCount()==2);}
  else if(scenario=="scan-foreign-duplicate"){completeScan();pump();nativeEvent(WIFI_EVENT,WIFI_EVENT_SCAN_DONE);pump();s.update(nowMs);pump();s.update(nowMs);assert(s.ready()&&s.resultStatus()!=ESP_OK);}
  else if(scenario=="scan-expire-ready"){completeScan();pump();s.update(nowMs);pump();s.update(nowMs);assert(s.resultsValid(nowMs));nowMs+=10001;wifi_ap_record_t record{};assert(!s.resultsValid(nowMs)&&!s.copyResult(0,record));}
  else if(scenario=="scan-old-results"){completeScan();pump();nowMs+=11000;s.update(nowMs);pump();s.update(nowMs);assert(s.ready()&&s.resultStatus()!=ESP_OK);}
  else assert(false);
  return 0;
 }
 NetworkManager n;visible={ap(1,-75)};
 if(scenario=="initial-strongest"){visible={ap(1,-75),ap(2,-40),ap(3,-65)};boot(n);assert(attempts.size()==1&&attempts[0]==2);return 0;}
 if(scenario=="initial-bad-strongest"){visible.push_back(ap(2,-40));failures[2]=true;WifiCredentials c;c.ssid="brew";c.password="password";n.begin(c);run(n,25000);assert(n.isConnected()&&attempts.size()>=2&&attempts[0]==2&&attempts[1]==1);return 0;}
 if(scenario=="init-failure-retry"){storageError=ESP_FAIL;WifiCredentials c;c.ssid="brew";c.password="password";n.begin(c);run(n,9000);assert(attempts.empty());storageError=0;run(n,5000);assert(n.isConnected());return 0;}
 if(scenario=="rollover")nowMs=UINT32_MAX-2000;
 boot(n);const int originalScans=scans;const int originalDisconnects=connectedDisconnects;
 if(scenario=="healthy-optimization"){current.rssi=-65;visible.push_back(ap(2,-35));run(n,880000);assert(scans==originalScans);run(n,25000);assert(n.isConnected()&&current.bssid[5]==2);}
 else if(scenario=="weak-optimization"||scenario=="rollover"){visible.push_back(ap(2,-40));run(n,65000);assert(n.isConnected()&&current.bssid[5]==2);}
 else if(scenario=="single-ap"){run(n,610000);assert(n.isConnected()&&connectedDisconnects==originalDisconnects);}
 else if(scenario=="minor-improvement"||scenario=="equal"||scenario=="worse"){visible.push_back(ap(2,scenario=="minor-improvement"?-66:scenario=="equal"?-75:-85));run(n,65000);assert(current.bssid[5]==1&&connectedDisconnects==originalDisconnects);}
 else if(scenario=="hysteresis-boundary"){visible.push_back(ap(2,-65));run(n,65000);assert(current.bssid[5]==2);}
 else if(scenario=="ssid-auth-filter"){visible={ap(2,-20,"other"),ap(3,-30,""),ap(4,-35)};visible.back().authmode=WIFI_AUTH_OPEN;run(n,65000);assert(current.bssid[5]==1&&connectedDisconnects==originalDisconnects);}
 else if(scenario=="failed-switch-restore"){visible.push_back(ap(2,-40));failures[2]=true;run(n,80000);assert(n.isConnected()&&current.bssid[5]==1&&attempts.size()==3&&attempts[1]==2&&attempts[2]==1);run(n,300000);assert(attempts.size()==3);}
 else if(scenario=="cooldown"){visible.push_back(ap(2,-60));run(n,65000);current.rssi=-80;visible={ap(1,-50),ap(2,-80)};const auto before=attempts.size();run(n,230000);assert(attempts.size()==before);run(n,85000);assert(current.bssid[5]==1);}
 else if(scenario=="fallback-success"||scenario=="fallback-failure"){esp_wifi_disconnect();pump();scanError=ESP_ERR_WIFI_STATE;if(scenario=="fallback-failure")autoConnect=false;run(n,15000);assert(std::find(attempts.begin(),attempts.end(),0)!=attempts.end());if(autoConnect)assert(n.isConnected());else assert(!n.isConnected());}
 else if(scenario=="fallback-recheck"){esp_wifi_disconnect();pump();scanError=ESP_ERR_WIFI_STATE;current.rssi=-60;visible={ap(1,-60)};run(n,10000);assert(n.isConnected());scanError=0;visible.push_back(ap(2,-35));int before=scans;run(n,65000);assert(scans>before&&current.bssid[5]==2);}
 else if(scenario=="wrong-bssid"){visible.push_back(ap(2,-40));autoConnect=false;run(n,62000);assert(!n.isConnected());connectAs(ap(3,-30));pump();step(n);assert(!n.isConnected());}
 else if(scenario=="stale-connected"){visible.push_back(ap(2,-40));autoConnect=false;run(n,62000);statusValue=WL_CONNECTED;associated=true;current=ap(2,-40);step(n);assert(!n.isConnected());}
 else if(scenario=="missing-event-progress"){autoComplete=false;dropNative=true;run(n,70000);assert(n.isConnected());int before=scans;run(n,120000);assert(scans==before&&sensorTicks>1000&&connectedDisconnects==originalDisconnects);}
 else if(scenario=="core-first-retry"){associated=false;WiFiEventInfo_t info{};info.wifi_scan_done.status=200;nativeEvent(WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,info);pump();assert(hiddenRetries==1&&connecting);run(n,6000);assert(n.isConnected());}
 else if(scenario=="stale-begin-failed"){autoConnect=false;staleBeginFailure=true;visible.push_back(ap(2,-40));run(n,62000);assert(attempts.back()==2);connectAs(ap(2,-40));pump();step(n);assert(n.isConnected()&&current.bssid[5]==2);}
 else if(scenario=="begin-api-failure"){beginError=WL_CONNECT_FAILED;visible.push_back(ap(2,-40));run(n,62000);auto count=attempts.size();run(n,5000);assert(attempts.size()==count);run(n,10000);assert(attempts.size()>count);}
 else if(scenario=="stop-failure-reset"){autoComplete=false;stopError=ESP_FAIL;run(n,70000);assert(n.isConnected());n.requestReconnect("probe");run(n,50000);assert(!n.isConnected()&&scans==2&&sensorTicks>1000);}
 else if(scenario=="candidate-budget"){visible.clear();for(int i=0;i<300;++i)visible.push_back(ap(i%255,-80,"other"));visible.push_back(ap(2,-40));autoComplete=false;run(n,61000);assert(scanning);completeScan();pump();n.update();pump();n.update();auto before=attempts.size();for(int i=0;i<10;++i)step(n,1);assert(attempts.size()==before&&n.isConnected());run(n,5000);assert(current.bssid[5]==2);}
 else if(scenario=="candidate-expires"){visible={ap(2,-40)};for(int i=0;i<30;++i)visible.push_back(ap(3,-80,"other"));autoComplete=false;run(n,61000);completeScan();pump();n.update();pump();n.update();assert(n.isConnected());nowMs+=11000;n.update();run(n,3000);assert(n.isConnected()&&current.bssid[5]==1&&attempts.size()==1&&connectedDisconnects==originalDisconnects);}
 else if(scenario=="gateway-integration"){GatewayEndpointStore store;GatewayDiscovery discovery;ServerClient server;TemperatureTransmissionPolicy policy(1.0f);GatewayConnectionManager gateway(n,store,discovery,server,policy);gateway.update();assert(server.begins==1);server.registered=true;gateway.update();autoComplete=false;run(n,61000);gateway.update();assert(server.networkLosses==0);autoComplete=true;run(n,5000);esp_wifi_disconnect();pump();step(n);gateway.update();assert(server.networkLosses==1);run(n,6000);gateway.update();assert(server.begins==2&&sensorTicks>0);}
 else assert(false);
}
'''
SCENARIOS=('initial-strongest','initial-bad-strongest','init-failure-retry','healthy-optimization','weak-optimization','single-ap','minor-improvement','equal','worse','hysteresis-boundary','ssid-auth-filter','failed-switch-restore','cooldown','rollover','fallback-success','fallback-failure','fallback-recheck','wrong-bssid','stale-connected','missing-event-progress','core-first-retry','gateway-integration','scan-missing-bridge','scan-native-missing','scan-stop-fails','scan-fence-fails','scan-delayed-arduino','scan-before-deadline-delayed-loop','scan-cancel-late','scan-many','scan-progress','scan-error-status','scan-foreign-finished','scan-foreign-duplicate','scan-old-results','scan-counter-wrap','scan-expire-ready','stop-failure-reset','candidate-budget','candidate-expires','scan-late-native','scan-late-fence','stale-begin-failed','begin-api-failure')
class WifiRoamingBehaviorTests(unittest.TestCase):
 @classmethod
 def setUpClass(cls):
  cls.temporary,cls.executable=compile_harness(MAIN);cls.addClassCleanup(cls.temporary.cleanup)
 def scenario(self,name):subprocess.run([str(self.executable),name],check=True,timeout=10)
for name in SCENARIOS:
 def test(self,name=name):self.scenario(name)
 setattr(WifiRoamingBehaviorTests,'test_'+name.replace('-','_'),test)
if __name__=='__main__':unittest.main()
