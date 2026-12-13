"""Run the production NetworkManager with a controlled clock and WiFi double."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
STUBS = {
    "Arduino.h": r'''
#pragma once
#include <cstdint>
#include <string>
class String {
    std::string value;
public:
    String() = default;
    String(const char* text): value(text) {}
    bool isEmpty() const { return value.empty(); }
    const char* c_str() const { return value.c_str(); }
    bool operator!=(const String& other) const { return value != other.value; }
};
unsigned long millis();
struct SerialStub {
    template<class... T> void print(T...) {}
    template<class... T> void println(T...) {}
};
extern SerialStub Serial;
constexpr int HEX = 16;
''',
    "network/SerialLogger.h": '#pragma once\n',
    "WiFi.h": r'''
#pragma once
#include "Arduino.h"
#include <array>
#include <cassert>
#include <cstring>
#include <vector>
#include <functional>
constexpr int WL_IDLE_STATUS=0, WL_NO_SSID_AVAIL=1, WL_SCAN_COMPLETED=2,
 WL_CONNECTED=3, WL_CONNECT_FAILED=4, WL_CONNECTION_LOST=5, WL_DISCONNECTED=6;
constexpr int WIFI_STA=1, WIFI_ALL_CHANNEL_SCAN=1, WIFI_CONNECT_AP_BY_SIGNAL=1;
constexpr int WIFI_SCAN_RUNNING=-1, WIFI_SCAN_FAILED=-2, ARDUINO_EVENT_WIFI_SCAN_DONE=7;
using WiFiEvent_t = int;
struct WiFiEventInfo_t { struct { unsigned status=0; } wifi_scan_done; };
struct AP {
    String ssid;
    std::array<uint8_t,6> bssid;
    int rssi, channel;
    bool hasBssid = true;
    AP(const char* name, uint8_t id, int signal, int ch = 1):
        ssid(name), bssid{{2,0,0,0,0,id}}, rssi(signal), channel(ch) {}
};
struct Attempt { uint8_t id; int channel; };
class WifiStub {
public:
    int state = WL_DISCONNECTED, currentRssi = -75, currentChannel = 1;
    String currentSsid = "brew";
    std::array<uint8_t,6> currentBssid{{2,0,0,0,0,1}};
    bool currentBssidKnown = true, failures[256] = {};
    int disconnects=0, connectedDisconnects=0, scans=0, connectedScans=0, fallbacks=0;
    int scanError=0, stopRequests=0, deletes=0, polls=0, maxConcurrent=0;
    bool physicalScan=false, coreRunning=false, pendingCompletion=false, coreDone=false;
    unsigned long scanStarted=0;
    std::function<void(WiFiEvent_t,WiFiEventInfo_t)> scanCallback;
    std::vector<AP> visible, results;
    std::vector<Attempt> attempts;
    std::function<void()> duringScan;
    void mode(int) {}
    void setAutoReconnect(bool enabled) { assert(!enabled); }
    void persistent(bool enabled) { assert(!enabled); }
    void setScanMethod(int) {}
    void setSortMethod(int) {}
    int status() const { return state; }
    String SSID() const { return currentSsid; }
    String SSID(int i) const { assert(coreDone && !physicalScan); return results.at(i).ssid; }
    uint8_t* BSSID() { return currentBssidKnown ? currentBssid.data() : nullptr; }
    uint8_t* BSSID(int i) { return results.at(i).hasBssid ? results.at(i).bssid.data() : nullptr; }
    const char* BSSIDstr() const { return "02:00:00:00:00:01"; }
    int RSSI() const { return currentRssi; }
    int RSSI(int i) const { return results.at(i).rssi; }
    int channel() const { return currentChannel; }
    int channel(int i) const { return results.at(i).channel; }
    const char* localIP() const { return "192.0.2.1"; }
    const char* gatewayIP() const { return "192.0.2.2"; }
    const char* dnsIP() const { return "192.0.2.2"; }
    void disconnect(bool = false, bool = false) {
        ++disconnects;
        if (state == WL_CONNECTED) ++connectedDisconnects;
        state = WL_DISCONNECTED;
    }
    size_t onEvent(std::function<void(WiFiEvent_t,WiFiEventInfo_t)> callback, int event) {
        assert(event==ARDUINO_EVENT_WIFI_SCAN_DONE && !scanCallback);
        scanCallback=callback; return 1;
    }
    void removeEvent(size_t id) { assert(id==1); scanCallback=nullptr; }
    void scanDelete() { ++deletes; results.clear(); coreDone=false; }
    int16_t scanNetworks(bool async, bool hidden) {
        assert(async && hidden && !physicalScan && !pendingCompletion); ++scans;
        if (state == WL_CONNECTED) ++connectedScans;
        if (scanError) return scanError;
        physicalScan=coreRunning=pendingCompletion=true; scanStarted=millis();
        maxConcurrent=1; return WIFI_SCAN_RUNNING;
    }
    int16_t scanComplete() {
        ++polls;
        // Match the core: its own timeout clears SCANNING without stopping the
        // driver or draining a queued completion event. scanDelete doesn't stop it.
        if(coreRunning && millis()-scanStarted>6000) { coreRunning=false; return WIFI_SCAN_FAILED; }
        if(coreDone) return static_cast<int16_t>(results.size());
        return coreRunning ? WIFI_SCAN_RUNNING : WIFI_SCAN_FAILED;
    }
    void completeScan(unsigned status=0, bool notify=true) {
        assert(pendingCompletion);
        physicalScan=coreRunning=false;
        results=visible; coreDone=true;
        if(duringScan) duringScan();
        if(notify) deliverScanEvent(status);
    }
    void deliverScanEvent(unsigned status=0) {
        assert(pendingCompletion && scanCallback);
        pendingCompletion=false;
        WiFiEventInfo_t info; info.wifi_scan_done.status=status;
        scanCallback(ARDUINO_EVENT_WIFI_SCAN_DONE,info);
    }
    int stopScan() {
        ++stopRequests; physicalScan=false;
        // Cancellation is not event delivery. Keep core flags/results owned
        // until completeScan simulates the delayed Arduino event callback.
        return 0;
    }
    void begin(const char* ssid, const char*, int ch, const uint8_t* bssid, bool connect) {
        assert(connect && bssid);
        attempts.push_back({bssid[5], ch});
        if (failures[bssid[5]]) { state = WL_CONNECT_FAILED; return; }
        currentSsid = ssid; currentChannel = ch;
        std::memcpy(currentBssid.data(), bssid, 6);
        for (const auto& ap : visible)
            if (ap.bssid == currentBssid) currentRssi = ap.rssi;
        state = WL_CONNECTED;
    }
    void begin(const char*, const char*) { ++fallbacks; state = WL_CONNECT_FAILED; }
    void clearCounts() {
        disconnects = connectedDisconnects = scans = connectedScans = fallbacks = 0;
        attempts.clear();
    }
};
extern WifiStub WiFi;
''',
    "esp_wifi.h": r'''
#pragma once
#include "WiFi.h"
using esp_err_t = int;
inline esp_err_t esp_wifi_scan_stop() { return WiFi.stopScan(); }
''',
}

HARNESS = r'''
#include "network/NetworkManager.h"
#include "WiFi.h"
#include <cassert>
#include <climits>
#include <string>
SerialStub Serial;
WifiStub WiFi;
unsigned long nowMs = 100;
unsigned long millis() { return nowMs; }
void boot(NetworkManager& manager) {
    WifiCredentials credentials;
    credentials.ssid = "brew"; credentials.password = "password";
    WiFi.visible = { AP("brew",1,-75) };
    manager.begin(credentials);
    assert(WiFi.attempts.empty());
    nowMs += 499; manager.update(); assert(WiFi.scans == 0);
    ++nowMs; manager.update();
    assert(WiFi.attempts.empty() && WiFi.physicalScan);
    WiFi.completeScan(); manager.update();
    assert(WiFi.attempts.size() == 1 && WiFi.attempts.back().id == 1);
    manager.update(); assert(manager.isConnected());
    WiFi.clearCounts();
}
void finishScan(NetworkManager& manager) {
    const int scansBefore = WiFi.scans;
    nowMs += 499; manager.update(); assert(WiFi.scans == scansBefore);
    ++nowMs; manager.update(); assert(WiFi.scans == scansBefore + 1);
    if(WiFi.pendingCompletion) {
        assert(WiFi.physicalScan);
        WiFi.completeScan(); manager.update();
    }
}
void search(NetworkManager& manager) {
    nowMs += 60000;
    manager.update();
    assert(manager.isRoaming() && manager.isConnected());
    finishScan(manager);
    assert(!manager.isRoaming());
}
void unchanged(const NetworkManager& manager) {
    assert(manager.isConnected());
    assert(WiFi.connectedDisconnects == 0 && WiFi.disconnects == 0);
    assert(WiFi.attempts.empty() && WiFi.fallbacks == 0);
    assert(WiFi.connectedScans == WiFi.scans);
}
int main(int argc, char** argv) {
    assert(argc == 2);
    const std::string scenario = argv[1];
    if (scenario == "rollover" || scenario == "timeout-rollover") nowMs = ULONG_MAX - 62000;
    NetworkManager manager;
    boot(manager);
    if (scenario == "async-progress") {
        nowMs+=60000; manager.update(); nowMs+=500; manager.update();
        assert(WiFi.physicalScan && manager.isRoaming() && manager.isConnected());
        const int before=WiFi.deletes;
        for(int i=0;i<1000;++i) {
            ++nowMs; const unsigned long time=nowMs;
            manager.update(); assert(nowMs==time);
            assert(WiFi.scans==1 && WiFi.attempts.empty() && WiFi.deletes==before);
        }
        WifiCredentials credentials; credentials.ssid="brew";
        manager.begin(credentials); // repeated selection requests don't start another scan
        assert(WiFi.scans==1 && WiFi.maxConcurrent==1 && manager.isConnected());
        WiFi.completeScan(); manager.update();
        unchanged(manager); assert(WiFi.results.empty() && !manager.isRoaming());
    } else if (scenario == "core-result-before-event") {
        nowMs+=60000; manager.update(); nowMs+=500; manager.update();
        WiFi.visible.push_back(AP("brew",2,-50,6));
        WiFi.completeScan(0,false);
        manager.update(); assert(manager.isRoaming() && WiFi.attempts.empty());
        assert(!WiFi.results.empty());
        WiFi.deliverScanEvent(); manager.update();
        assert(WiFi.attempts.size()==1 && WiFi.attempts.back().id==2 && WiFi.results.empty());
    } else if (scenario == "completion-error") {
        nowMs+=60000; manager.update(); nowMs+=500; manager.update();
        WiFi.visible.push_back(AP("brew",2,-50,6));
        WiFi.completeScan(1); manager.update();
        unchanged(manager); assert(!manager.isRoaming() && WiFi.results.empty());
    } else if (scenario == "timeout" || scenario == "timeout-rollover" || scenario == "late-results") {
        nowMs+=60000; manager.update(); nowMs+=500; manager.update();
        const unsigned long started=nowMs;
        nowMs=started+4999; manager.update(); assert(manager.isRoaming() && WiFi.stopRequests==0);
        nowMs=started+5000; manager.update();
        assert(manager.isConnected() && !manager.isRoaming() && WiFi.stopRequests==1);
        assert(WiFi.scans==1 && WiFi.attempts.empty());
        nowMs+=7000; assert(WiFi.scanComplete()==WIFI_SCAN_FAILED); // core timeout isn't an event barrier
        manager.update(); assert(WiFi.scans==1);
        nowMs+=60000; manager.update(); assert(WiFi.scans==1 && WiFi.stopRequests==1);
        WiFi.visible.push_back(AP("brew",2,-40,6)); // old result looks attractive but must be discarded
        WiFi.completeScan(); manager.update();
        assert(WiFi.results.empty() && WiFi.attempts.empty() && manager.isConnected());
        WiFi.visible={AP("brew",1,-75)};
        search(manager); unchanged(manager); assert(WiFi.scans==2);
    } else if (scenario == "timeout-at-completion") {
        nowMs+=60000; manager.update(); nowMs+=500; manager.update();
        nowMs+=5000; WiFi.visible.push_back(AP("brew",2,-40,6)); WiFi.completeScan();
        manager.update(); assert(WiFi.attempts.empty() && manager.isConnected());
        manager.update(); assert(WiFi.results.empty() && WiFi.scans==1);
    } else if (scenario == "timeout-disconnected") {
        WiFi.state=WL_CONNECTION_LOST;
        nowMs+=10000; manager.update(); nowMs+=500; manager.update();
        nowMs+=5000; manager.update(); assert(WiFi.stopRequests==1 && WiFi.fallbacks==0);
        nowMs+=1499; manager.update(); assert(WiFi.scans==1 && WiFi.fallbacks==0);
        ++nowMs; manager.update(); assert(WiFi.scans==1 && WiFi.fallbacks==1);
        nowMs+=10000; manager.update(); assert(WiFi.scans==1 && WiFi.fallbacks==2);
        WiFi.completeScan(); manager.update(); assert(WiFi.results.empty() && WiFi.attempts.empty());
    } else if (scenario == "async-error-retry") {
        WiFi.state=WL_CONNECTION_LOST;
        nowMs+=10000; manager.update(); nowMs+=500; manager.update();
        WiFi.completeScan(1); manager.update(); assert(WiFi.fallbacks==0);
        nowMs+=1499; manager.update(); assert(WiFi.scans==1);
        ++nowMs; manager.update(); assert(WiFi.scans==2 && WiFi.physicalScan);
        WiFi.completeScan(1); manager.update(); assert(WiFi.fallbacks==1 && WiFi.results.empty());
    } else if (scenario == "loss-while-running") {
        nowMs+=60000; manager.update(); nowMs+=500; manager.update();
        WiFi.state=WL_CONNECTION_LOST;
        for(int i=0;i<100;++i) { ++nowMs; manager.update(); assert(!manager.isConnected()); }
        assert(WiFi.scans==1 && WiFi.attempts.empty());
        WiFi.completeScan(); manager.update(); manager.update();
        assert(manager.isConnected() && WiFi.attempts.back().id==1 && WiFi.results.empty());
    } else if (scenario == "cancel-restart") {
        nowMs+=60000; manager.update(); nowMs+=500; manager.update();
        manager.requestReconnect("test cancellation");
        assert(WiFi.stopRequests==1 && !manager.isConnected());
        nowMs+=1000; manager.update(); assert(WiFi.scans==1 && WiFi.fallbacks==1);
        WiFi.visible.push_back(AP("brew",2,-40,6));
        WiFi.completeScan(); manager.update();
        assert(WiFi.results.empty() && WiFi.attempts.empty());
        nowMs+=10000; manager.update(); finishScan(manager); manager.update();
        assert(manager.isConnected() && WiFi.attempts.back().id==2);
    } else if (scenario == "busy-scan") {
        nowMs+=60000; manager.update();
        assert(WiFi.scanNetworks(true,true)==WIFI_SCAN_RUNNING);
        nowMs+=500; manager.update();
        assert(WiFi.scans==1 && WiFi.stopRequests==1 && manager.isConnected());
        WiFi.completeScan(); manager.update(); assert(WiFi.results.empty() && WiFi.attempts.empty());
    } else if (scenario == "single-ap") {
        for (int i=0; i<10; ++i) { search(manager); unchanged(manager); }
    } else if (scenario == "fluctuating") {
        for (int rssi : {-69,-75,-71,-68,-70,-76,-65,-72}) {
            WiFi.currentRssi = rssi;
            nowMs += 60000; manager.update();
            if (manager.isRoaming()) finishScan(manager);
            unchanged(manager);
        }
    } else if (scenario == "worse" || scenario == "minor-improvement" || scenario == "equal") {
        int signal = scenario == "worse" ? -80 : scenario == "equal" ? -75 : -66;
        WiFi.visible.push_back(AP("brew",2,signal));
        search(manager); unchanged(manager);
    } else if (scenario == "ssid-bssid-filter") {
        WiFi.visible = {AP("brew",1,-30), AP("unrelated",2,-20), AP("",3,-10), AP("brew",4,-40)};
        WiFi.visible.back().hasBssid = false;
        search(manager); unchanged(manager);
    } else if (scenario == "stronger" || scenario == "hysteresis-boundary") {
        WiFi.visible.push_back(AP("brew",2,-65,6));
        if (scenario == "stronger") WiFi.visible.push_back(AP("brew",3,-55,11));
        search(manager);
        assert(WiFi.connectedScans == 1 && WiFi.connectedDisconnects == 1);
        assert(WiFi.attempts.size() == 1);
        assert(WiFi.attempts.back().id == (scenario == "stronger" ? 3 : 2));
        assert(WiFi.attempts.back().channel == (scenario == "stronger" ? 11 : 6));
        manager.update(); assert(manager.isConnected());
    } else if (scenario == "scan-error" || scenario == "no-match") {
        if (scenario == "scan-error") WiFi.scanError = -2;
        else WiFi.visible.clear();
        for (int i=0; i<3; ++i) { search(manager); unchanged(manager); }
    } else if (scenario == "signal-recovered") {
        WiFi.visible.push_back(AP("brew",2,-40));
        WiFi.duringScan = [] { WiFi.currentRssi = -68; };
        search(manager); unchanged(manager);
    } else if (scenario == "unknown-current-bssid") {
        WiFi.currentBssidKnown = false;
        WiFi.visible.push_back(AP("brew",2,-40));
        search(manager); unchanged(manager);
    } else if (scenario == "cooldown" || scenario == "rollover") {
        WiFi.visible.push_back(AP("brew",2,-60,6));
        search(manager);
        const unsigned long attemptAt = nowMs;
        manager.update();
        WiFi.currentRssi = -80;
        WiFi.visible = {AP("brew",1,-60),AP("brew",2,-80,6)};
        nowMs = attemptAt + 60000; manager.update();
        nowMs = attemptAt + 299999; manager.update();
        assert(!manager.isRoaming() && WiFi.scans == 1 && WiFi.attempts.size() == 1);
        nowMs = attemptAt + 300000; manager.update();
        assert(manager.isRoaming() && manager.isConnected());
        finishScan(manager);
        assert(WiFi.attempts.size() == 2 && WiFi.attempts.back().id == 1);
    } else if (scenario == "connection-loss" || scenario == "loss-in-cooldown") {
        if (scenario == "loss-in-cooldown") {
            WiFi.visible.push_back(AP("brew",2,-60,6));
            search(manager); manager.update();
        }
        WiFi.state = WL_CONNECTION_LOST;
        WiFi.visible = {AP("brew",3,-80,11)}; // even a weak AP is usable after actual loss
        nowMs += 10000; manager.update();
        assert(manager.isRoaming() && !manager.isConnected());
        finishScan(manager); manager.update();
        assert(manager.isConnected() && WiFi.attempts.back().id == 3);
    } else if (scenario == "failed-switch" || scenario == "failed-restore") {
        WiFi.visible.push_back(AP("brew",2,-60,6));
        WiFi.failures[2] = true;
        if (scenario == "failed-restore") WiFi.failures[1] = true;
        search(manager);
        const unsigned long attemptAt = nowMs;
        assert(!manager.isConnected() && WiFi.attempts.size() == 1);
        nowMs += 9999; manager.update(); assert(WiFi.attempts.size() == 1);
        ++nowMs; manager.update();
        assert(WiFi.attempts.size() == 2 && WiFi.attempts.back().id == 1);
        assert(WiFi.attempts.back().channel == 1);
        if (scenario == "failed-restore") {
            nowMs += 10000; manager.update(); assert(manager.isRoaming());
            WiFi.failures[2] = false;
            finishScan(manager); manager.update();
            assert(manager.isConnected() && WiFi.attempts.back().id == 2);
        } else {
            manager.update(); assert(manager.isConnected());
            nowMs = attemptAt + 299999; manager.update();
            assert(WiFi.scans == 1 && !manager.isRoaming());
        }
    } else if (scenario == "loss-during-scan") {
        WiFi.duringScan = [] { WiFi.state = WL_CONNECTION_LOST; };
        search(manager); manager.update();
        assert(manager.isConnected() && WiFi.attempts.back().id == 1);
        assert(WiFi.connectedDisconnects == 0);
    } else if (scenario == "disconnected-scan-fallback") {
        WiFi.state = WL_CONNECTION_LOST; WiFi.scanError = -2;
        nowMs += 10000; manager.update(); finishScan(manager);
        assert(WiFi.fallbacks == 0);
        nowMs += 1499; manager.update(); assert(WiFi.scans == 1);
        ++nowMs; manager.update();
        assert(WiFi.scans == 2 && WiFi.fallbacks == 1);
    } else assert(false);
}
'''


class WifiRoamingBehaviorTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.directory.cleanup)
        directory = Path(cls.directory.name)
        for name, content in STUBS.items():
            path = directory / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content)
        harness = directory / "roaming.cpp"
        harness.write_text(HARNESS)
        cls.executable = directory / "roaming"
        subprocess.run([
            "g++", "-std=c++14", "-Wall", "-Wextra", "-Werror", "-I", str(directory),
            "-I", str(ROOT / "include"), str(harness),
            str(ROOT / "src/network/NetworkManager.cpp"), "-o", str(cls.executable),
        ], check=True)

    def run_scenario(self, name):
        subprocess.run([str(self.executable), name], check=True, timeout=5)


def add_scenario(name):
    def test(self):
        self.run_scenario(name)
    setattr(WifiRoamingBehaviorTests, "test_" + name.replace("-", "_"), test)


for scenario in (
    "single-ap", "fluctuating", "worse", "equal", "minor-improvement",
    "ssid-bssid-filter", "stronger", "hysteresis-boundary", "scan-error", "no-match",
    "signal-recovered", "unknown-current-bssid", "cooldown", "connection-loss",
    "loss-in-cooldown", "failed-switch", "failed-restore", "loss-during-scan",
    "disconnected-scan-fallback", "rollover",
    "async-progress", "core-result-before-event", "completion-error", "async-error-retry",
    "timeout", "timeout-rollover", "late-results", "timeout-at-completion",
    "timeout-disconnected", "loss-while-running", "cancel-restart", "busy-scan",
):
    add_scenario(scenario)


if __name__ == "__main__":
    unittest.main()
