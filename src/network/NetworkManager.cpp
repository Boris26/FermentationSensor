#include "network/NetworkManager.h"
#include "network/WifiPolicy.h"
#include "network/SerialLogger.h"
#include <WiFi.h>
#include <cstring>
namespace {
void bssid(const uint8_t* value) {
    for (unsigned i=0;i<6;++i) { if(i) Serial.print(':'); if(value[i]<16) Serial.print('0'); Serial.print(value[i],HEX); }
}
void result(const char* operation, int code) {
    Serial.print("WIFI_API operation="); Serial.print(operation); Serial.print(" result="); Serial.println(code);
}
}
NetworkManager::~NetworkManager() {
    if(_eventId) WiFi.removeEvent(_eventId);
    if(_nativeHandler) esp_event_handler_instance_unregister(WIFI_EVENT,ESP_EVENT_ANY_ID,_nativeHandler);
    if(_ipHandler) esp_event_handler_instance_unregister(IP_EVENT,IP_EVENT_STA_GOT_IP,_ipHandler);
}
bool NetworkManager::same(const uint8_t* a,const uint8_t* b) const { return std::memcmp(a,b,6)==0; }
bool NetworkManager::currentAp(wifi_ap_record_t& ap) const {
    return esp_wifi_sta_get_ap_info(&ap)==ESP_OK && std::strcmp(reinterpret_cast<const char*>(ap.ssid),_credentials.ssid.c_str())==0;
}
bool NetworkManager::isConnected() const {
    if(!_initialized || (_state!=State::Online && _state!=State::Selecting)) return false;
    wifi_ap_record_t ap{};
    return WiFi.status()==WL_CONNECTED && currentAp(ap);
}
bool NetworkManager::isRoaming() const { return _state==State::Selecting || _state==State::Quiescing || _state==State::Connecting; }
void NetworkManager::nativeEvent(void* arg,esp_event_base_t base,int32_t id,void* data) {
    auto* self=static_cast<NetworkManager*>(arg);
    if(base==IP_EVENT) {
        self->_gotIpAssociation.store(self->_associationSequence.load(std::memory_order_relaxed),std::memory_order_relaxed);
        self->_gotIpSequence.fetch_add(1,std::memory_order_release);
        return;
    }
    if(id==WIFI_EVENT_STA_CONNECTED) { self->_associationSequence.fetch_add(1,std::memory_order_release); return; }
    if(id!=WIFI_EVENT_STA_DISCONNECTED) return;
    self->_disconnectReason.store(static_cast<wifi_event_sta_disconnected_t*>(data)->reason,std::memory_order_relaxed);
    self->_disconnectSequence.fetch_add(1,std::memory_order_release);
}
void NetworkManager::begin(const WifiCredentials& credentials) {
    if(_initialized) return;
    _credentials=credentials;
    _since=static_cast<uint32_t>(millis());
    if(!_credentials.isValid()) return;
    WiFi.persistent(false);
    if(!WiFi.mode(WIFI_STA)) { result("mode",ESP_FAIL); return; }
    const esp_err_t storage=esp_wifi_set_storage(WIFI_STORAGE_RAM);
    result("storage_ram",storage);
    if(storage!=ESP_OK) return;
    WiFi.setAutoReconnect(false);
    const esp_err_t registered=_nativeHandler ? ESP_OK : esp_event_handler_instance_register(WIFI_EVENT,ESP_EVENT_ANY_ID,&NetworkManager::nativeEvent,this,&_nativeHandler);
    result("disconnect_observer",registered);
    if(registered!=ESP_OK) return;
    const esp_err_t ipRegistered=_ipHandler ? ESP_OK : esp_event_handler_instance_register(IP_EVENT,IP_EVENT_STA_GOT_IP,&NetworkManager::nativeEvent,this,&_ipHandler);
    result("ip_observer",ipRegistered);
    if(ipRegistered!=ESP_OK || !_scan.begin()) return;
    _initialized=true;
    quiesce(static_cast<uint32_t>(millis()),Action::Scan);
}
void NetworkManager::quiesce(uint32_t now,Action action) {
    _state=State::Quiescing; _action=action; _since=now; _barrierStarted=false;
    const esp_err_t error=esp_wifi_disconnect();
    result("disconnect",error);
    // The core may perform its one initial retry before its Arduino callback.
    // Never start another association in this update; native AP state and a
    // settling interval are checked first. Scan STATE errors remain retryable.
}
void NetworkManager::requestReconnect(const char* reason) {
    if(!_initialized || _state==State::Quiescing) return;
    Serial.print("WIFI_RECONNECT reason="); Serial.println(reason);
    _scan.cancel(static_cast<uint32_t>(millis()));
    _restore=false;
    quiesce(static_cast<uint32_t>(millis()),Action::Scan);
}
void NetworkManager::startScan(uint32_t now) {
    const esp_err_t error=_scan.start(now,++_scanGeneration);
    result("scan_start",error);
    if(error==ESP_OK) { _resultCursor=0; _foundCandidate=false; _state=State::Selecting; return; }
    if(isConnected()) { keep(now); return; }
    if(++_scanFailures>=2) quiesce(now,Action::Fallback);
    else { _state=State::Offline; _since=now; }
}
bool NetworkManager::excluded(const uint8_t* address,uint32_t now) const {
    for(const auto& item:_failed) if(item.used && uint32_t(now-item.at)<WifiPolicy::FailureTtlMs && same(item.bssid,address)) return true;
    return false;
}
void NetworkManager::rememberFailure(uint32_t now) {
    if(_fallback) return;
    for(auto& item:_failed) if(item.used && same(item.bssid,_target.bssid)) { item.at=now; return; }
    auto& item=_failed[_failedCursor++%8]; std::memcpy(item.bssid,_target.bssid,6); item.at=now; item.used=true;
}
void NetworkManager::keep(uint32_t now) { _state=State::Online; _lastCheck=now; _fallbackCheck=false; }
void NetworkManager::select(uint32_t now) {
    wifi_ap_record_t current{};
    const bool connected=WiFi.status()==WL_CONNECTED && currentAp(current);
    bool& found=_foundCandidate; wifi_ap_record_t& best=_best;
    if(!_scan.resultsValid(now)) { found=false; _resultCursor=_scan.resultCount(); }
    if(_scan.resultsValid(now)) {
        unsigned budget=8;
        while(_resultCursor<_scan.resultCount() && budget--) {
            const uint16_t i=_resultCursor++;
            wifi_ap_record_t ap{};
            if(!_scan.copyResult(i,ap)) continue;
            if(std::strcmp(reinterpret_cast<const char*>(ap.ssid),_credentials.ssid.c_str())!=0 || excluded(ap.bssid,now)) continue;
            if(!_credentials.password.isEmpty() && ap.authmode<WIFI_AUTH_WPA2_PSK) continue;
            Serial.print("WIFI_AP_CANDIDATE scan_generation="); Serial.print(_scanGeneration); Serial.print(" bssid="); bssid(ap.bssid); Serial.print(" rssi="); Serial.println(ap.rssi);
            if(connected && (same(ap.bssid,current.bssid) || int(ap.rssi)-int(current.rssi)<WifiPolicy::ImprovementDb)) continue;
            if(!found || ap.rssi>best.rssi) { best=ap; found=true; }
        }
    }
    if(_scan.resultStatus()==ESP_OK && _resultCursor<_scan.resultCount()) return;
    if(found && connected && (same(best.bssid,current.bssid) ||
        !WifiPolicy::switchAllowed(now,_lastRoam,_cooldown,current.rssi,best.rssi))) found=false;
    if(!_scan.resultsValid(static_cast<uint32_t>(millis()))) found=false;
    _scan.release();
    if(!found) {
        if(connected) { Serial.println("WIFI_AP_KEEP_CURRENT"); keep(now); }
        else if(++_scanFailures>=2) quiesce(now,Action::Fallback);
        else { _state=State::Offline; _since=now; }
        return;
    }
    _scanFailures=0; _target=best; _restore=connected;
    if(connected) { _previous=current; _lastRoam=now; _cooldown=true; }
    quiesce(now,Action::Target);
}
void NetworkManager::startConnect(uint32_t now,bool fallback) {
    _fallback=fallback; _since=now; ++_connectionGeneration;
    _gotIpBaseline=_gotIpSequence.load(std::memory_order_acquire);
    _associationBaseline=_associationSequence.load(std::memory_order_acquire);
    _state=State::Connecting;
    WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN); WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
    Serial.print("WIFI_CONNECT generation="); Serial.print(_connectionGeneration); Serial.print(" fallback="); Serial.print(fallback); Serial.print(" target_bssid="); if(fallback) Serial.print("automatic"); else bssid(_target.bssid); Serial.println();
    const wl_status_t status=fallback ? WiFi.begin(_credentials.ssid.c_str(),_credentials.password.c_str()) : WiFi.begin(_credentials.ssid.c_str(),_credentials.password.c_str(),_target.primary,_target.bssid,true);
    result("begin",status);
    // begin() also returns the pre-existing asynchronous Arduino status on a
    // successful API start. A FAILED value alone cannot identify a new failure.
    // Log it, then use fresh association/IP evidence or the bounded deadline.
}
void NetworkManager::connectionFailed(uint32_t now,const char* reason) {
    Serial.print("WIFI_CONNECT_FAILED generation="); Serial.print(_connectionGeneration); Serial.print(" reason="); Serial.println(reason);
    rememberFailure(now);
    if(_restore) { _restore=false; _target=_previous; quiesce(now,Action::Target); }
    else quiesce(now,Action::Scan);
}
void NetworkManager::update() {
    const uint32_t now=static_cast<uint32_t>(millis());
    if(!_initialized) {
        if(_credentials.isValid() && uint32_t(now-_since)>=WifiPolicy::ConnectTimeoutMs) begin(_credentials);
        return;
    }
    _scan.update(now);
    const uint32_t disconnected=_disconnectSequence.load(std::memory_order_acquire);
    if(disconnected!=_seenDisconnect) {
        _seenDisconnect=disconnected;
        Serial.print("WIFI_DISCONNECTED sequence="); Serial.print(disconnected); Serial.print(" reason="); Serial.println(_disconnectReason.load());
        if(_state==State::Quiescing) _since=now;
    }
    if(_state==State::Quiescing) {
        if(_scan.ready()) _scan.release();
        if(_scan.busy()) return;
        if(!_barrierStarted) {
            if(!_scan.canConnect()) {
                if(uint32_t(now-_lastLog)>=WifiPolicy::RssiLogMs) {
                    Serial.println("WIFI_RECOVERY_BLOCKED reason=scan_stop_unconfirmed restart_required");
                    _lastLog=now;
                }
                return;
            }
            _barrierStarted=_scan.beginBarrier(now);
            return;
        }
        if(_scan.barrierFailed()) {
            // No invented acknowledgement: retry the queue barrier without
            // disturbing a live driver or starting a competing association.
            _barrierStarted=false; _since=now;
            return;
        }
        if(!_scan.barrierReady() || uint32_t(now-_since)<WifiPolicy::SettleMs || !_scan.canConnect()) return;
        wifi_ap_record_t ap{};
        if(esp_wifi_sta_get_ap_info(&ap)==ESP_OK) {
            if(uint32_t(now-_since)>=WifiPolicy::ConnectTimeoutMs) quiesce(now,_action);
            return;
        }
        if(_action==Action::Scan && !_scan.degraded()) startScan(now);
        else startConnect(now,_action==Action::Fallback || _scan.degraded());
        return;
    }
    if(_state==State::Selecting) {
        if(_scan.ready()) select(now);
        else if(_scan.degraded()) {
            wifi_ap_record_t ap{};
            if(WiFi.status()==WL_CONNECTED && currentAp(ap)) keep(now);
            else { _state=State::Offline; _since=now; }
        }
        return;
    }
    if(_state==State::Connecting) {
        wifi_ap_record_t ap{};
        if(_gotIpSequence.load(std::memory_order_acquire)!=_gotIpBaseline && _gotIpAssociation.load(std::memory_order_acquire)!=_associationBaseline && WiFi.status()==WL_CONNECTED && currentAp(ap) && (_fallback || same(ap.bssid,_target.bssid))) {
            Serial.print("WIFI_CONNECTED generation="); Serial.print(_connectionGeneration); Serial.print(" target_bssid="); bssid(_target.bssid); Serial.print(" actual_bssid="); bssid(ap.bssid); Serial.print(" channel="); Serial.print(ap.primary); Serial.print(" rssi="); Serial.println(ap.rssi);
            Serial.print("WIFI_ROUTE ip="); Serial.print(WiFi.localIP()); Serial.print(" gateway="); Serial.print(WiFi.gatewayIP()); Serial.print(" dns="); Serial.println(WiFi.dnsIP());
            _restore=false; keep(now); _fallbackCheck=_fallback; _lastLog=now;
        } else if(uint32_t(now-_since)>=WifiPolicy::ConnectTimeoutMs) connectionFailed(now,"timeout_or_bssid_mismatch");
        return;
    }
    if(_state==State::Offline) {
        if(uint32_t(now-_since)>=WifiPolicy::RetryMs) quiesce(now,_scan.degraded()?Action::Fallback:Action::Scan);
        return;
    }
    wifi_ap_record_t ap{};
    if(WiFi.status()!=WL_CONNECTED || !currentAp(ap)) { _restore=false; quiesce(now,Action::Scan); return; }
    if(uint32_t(now-_lastLog)>=WifiPolicy::RssiLogMs) { Serial.print("WIFI_RSSI rssi="); Serial.println(ap.rssi); _lastLog=now; }
    // The cooldown throttles actual switches, not weak/fallback observations.
    if(WifiPolicy::searchDue(now,_lastCheck,ap.rssi,_fallbackCheck)) startScan(now);
}
