#pragma once
#include <Arduino.h>
#include <atomic>
#include <esp_wifi.h>
#include <esp_event.h>
#include "network/WifiCredentials.h"
#include "network/WifiScanSession.h"

class NetworkManager {
public:
    ~NetworkManager();
    void begin(const WifiCredentials& credentials);
    void update();
    bool isConnected() const;
    bool isRoaming() const;
    void requestReconnect(const char* reason);
private:
    enum class State : uint8_t { Offline, Quiescing, Selecting, Connecting, Online };
    enum class Action : uint8_t { Scan, Target, Fallback };
    struct FailedAp { uint8_t bssid[6]{}; uint32_t at=0; bool used=false; };
    static void nativeEvent(void*, esp_event_base_t, int32_t, void*);
    void quiesce(uint32_t now, Action action);
    void startScan(uint32_t now);
    void select(uint32_t now);
    void startConnect(uint32_t now, bool fallback);
    void connectionFailed(uint32_t now, const char* reason);
    void rememberFailure(uint32_t now);
    bool excluded(const uint8_t* bssid, uint32_t now) const;
    bool currentAp(wifi_ap_record_t& ap) const;
    bool same(const uint8_t* a,const uint8_t* b) const;
    void keep(uint32_t now);
    bool _recoveryBlockedLogged = false;
    bool _hasLastConnectedAp = false;
    uint8_t _lastConnectedBssid[6] = {};
    WifiCredentials _credentials;
    WifiScanSession _scan;
    State _state=State::Offline;
    Action _action=Action::Scan;
    wifi_ap_record_t _target{}, _previous{}, _best{};
    uint16_t _resultCursor=0;
    bool _foundCandidate=false;
    FailedAp _failed[8]{};
    uint8_t _failedCursor=0, _scanFailures=0;
    bool _restore=false, _fallback=false, _fallbackCheck=false, _cooldown=false;
    bool _initialized=false, _barrierStarted=false;
    uint32_t _since=0, _lastCheck=0, _lastRoam=0, _lastLog=0;
    uint32_t _connectionGeneration=0, _scanGeneration=0, _gotIpBaseline=0, _associationBaseline=0, _seenDisconnect=0;
    std::atomic<uint32_t> _associationSequence{0}, _gotIpAssociation{0};
    std::atomic<uint32_t> _gotIpSequence{0}, _disconnectSequence{0}, _disconnectReason{0};
    size_t _eventId=0;
    esp_event_handler_instance_t _nativeHandler=nullptr, _ipHandler=nullptr;
};
