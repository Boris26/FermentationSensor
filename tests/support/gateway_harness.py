"""Host doubles for the real app GatewayConnectionManager state machine."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
STUBS = {
    "Arduino.h": r'''
#pragma once
#include <cstdint>
unsigned long millis();
struct SerialStub { template<class... T> void print(T...) {} template<class... T> void println(T...) {} };
extern SerialStub Serial;
''',
    "Events.h": '#pragma once\n#include <vector>\n#include <string>\nextern std::vector<std::string> events;\n',
    "network/GatewayEndpoint.h": r'''
#pragma once
struct GatewayEndpoint { bool valid=true; int id=1; bool isValid() const { return valid; } };
''',
    "network/NetworkManager.h": r'''
#pragma once
class NetworkManager {
public:
    bool connected=true,roaming=false;
    unsigned resets=0;
    bool isConnected() const { return connected; }
    bool isRoaming() const { return roaming; }
    void requestReconnect(const char*) { ++resets; connected=false; }
};
''',
    "network/GatewayDiscovery.h": r'''
#pragma once
#include "network/GatewayEndpoint.h"
class GatewayDiscovery {
public:
    bool running=false,resultPending=false;
    unsigned starts=0,updates=0,stops=0;
    GatewayEndpoint result{true,2};
    void start() { ++starts; running=true; }
    void update() { ++updates; }
    void stop() { ++stops; running=false; }
    bool isRunning() const { return running; }
    bool takeResult(GatewayEndpoint& output) {
        if(!resultPending) return false;
        output=result; resultPending=false; running=false; return true;
    }
};
''',
    "network/ServerClient.h": r'''
#pragma once
#include "Events.h"
#include "network/GatewayEndpoint.h"
class ServerClient {
public:
    bool connected=false,registered=false,connectOnBegin=true,incrementFailure=false;
    uint8_t failures=0;
    unsigned begins=0,updates=0,stops=0,networkLosses=0;
    void begin(const GatewayEndpoint& endpoint) {
        ++begins; connected=connectOnBegin;
        events.push_back("connect"+std::to_string(endpoint.id));
    }
    void update() { ++updates; if(incrementFailure) ++failures; }
    void stop() { ++stops; connected=false; registered=false; }
    void onNetworkDisconnected() { ++networkLosses; }
    bool isConnected() const { return connected; }
    bool isRegistered() const { return registered; }
    uint8_t failedConnectionCycles() const { return failures; }
    unsigned long currentReconnectDelayMs() const { return 1000; }
};
''',
    "storage/GatewayEndpointStore.h": r'''
#pragma once
#include "Events.h"
#include "network/GatewayEndpoint.h"
class GatewayEndpointStore {
public:
    GatewayEndpoint cached;
    unsigned loads=0,saves=0;
    GatewayEndpoint load() { ++loads; events.push_back("load"); return cached; }
    bool save(const GatewayEndpoint& endpoint) {
        ++saves; cached=endpoint; events.push_back("save"+std::to_string(endpoint.id)); return true;
    }
};
''',
}
HARNESS = r'''
#include "Arduino.h"
#include "Events.h"
#include "app/GatewayConnectionManager.h"
#include "network/GatewayDiscovery.h"
#include "network/NetworkManager.h"
#include "network/ServerClient.h"
#include "network/TemperatureTransmissionPolicy.h"
#include "storage/GatewayEndpointStore.h"
#include "config/Config.h"
#include <algorithm>
#include <cassert>
SerialStub Serial;
std::vector<std::string> events;
unsigned long now=0;
unsigned long millis() { return now; }
int main(int argc,char** argv) {
    assert(argc==2); std::string scenario=argv[1];
    NetworkManager network;
    GatewayEndpointStore store;
    GatewayDiscovery discovery;
    ServerClient server;
    TemperatureTransmissionPolicy policy(1.0f);
    GatewayConnectionManager manager(network,store,discovery,server,policy);
    if(scenario=="valid-cache") {
        manager.update();
        assert(store.loads==1 && server.begins==1 && server.updates==0);
        assert(discovery.starts==0 && store.saves==0);
        assert(events.size()==2 && events[0]=="load" && events[1]=="connect1");
    } else if(scenario=="invalid-cache") {
        store.cached.valid=false; manager.update();
        assert(discovery.starts==1 && server.begins==0);
    } else if(scenario=="successful-cache") {
        manager.update(); server.registered=true; manager.update();
        assert(policy.isCurrentMeasurementRequested());
        assert(discovery.starts==0);
        server.registered=false; server.connected=false; server.failures=1;
        now=1000; manager.update();
        assert(discovery.starts==0 && network.resets==0); // confirmed cache isn't treated as first-boot failure
    } else if(scenario=="failed-cache") {
        server.connectOnBegin=false; server.failures=1; manager.update();
        assert(discovery.starts==1 && server.begins==1 && server.stops==1);
        assert(server.updates==0); // no duplicate attempt in one loop
    } else if(scenario=="discovered") {
        store.cached.valid=false; manager.update();
        discovery.resultPending=true; manager.update();
        assert(store.saves==1 && server.begins==1);
        auto saved=std::find(events.begin(),events.end(),"save2");
        auto connected=std::find(events.begin(),events.end(),"connect2");
        assert(saved!=events.end() && connected!=events.end() && saved<connected);
    } else if(scenario=="no-service") {
        store.cached.valid=false; manager.update(); discovery.running=false;
        manager.update();
        now=GATEWAY_DISCOVERY_RETRY_INTERVAL_MS-1; manager.update(); assert(discovery.starts==1);
        ++now; manager.update(); assert(discovery.starts==2 && server.begins==0);
    } else if(scenario=="runtime-retry") {
        manager.update(); server.registered=true; manager.update();
        server.connected=false; server.registered=false; server.incrementFailure=true;
        for(unsigned i=1;i<WIFI_RECOVERY_FAILURE_THRESHOLD;++i) {
            now+=1000; manager.update();
            assert(server.failures==i && discovery.starts==0 && network.resets==0);
        }
        now+=1000; manager.update();
        assert(network.resets==1 && discovery.starts==0);
    } else if(scenario=="no-wifi") {
        network.connected=false; manager.update();
        assert(store.loads==0 && discovery.updates==0 && server.updates==0 && server.begins==0);
        network.connected=true; manager.update();
        unsigned before=discovery.updates;
        network.connected=false; manager.update();
        assert(server.networkLosses==1 && server.stops==1 && discovery.stops==1);
        assert(discovery.updates==before && server.updates==0);
    } else assert(false);
}
'''


def compile_harness():
    temporary = tempfile.TemporaryDirectory()
    directory = Path(temporary.name)
    for name, content in STUBS.items():
        path = directory / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content)
    source = directory / "gateway.cpp"
    source.write_text(HARNESS)
    executable = directory / "gateway"
    subprocess.run([
        "g++", "-std=c++14", "-Wall", "-Wextra", "-Werror", "-I", str(directory),
        "-I", str(ROOT / "include"), str(source),
        str(ROOT / "src/app/GatewayConnectionManager.cpp"),
        str(ROOT / "src/network/TemperatureTransmissionPolicy.cpp"), "-o", str(executable),
    ], check=True)
    return temporary, executable
