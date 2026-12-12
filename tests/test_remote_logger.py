"""Execute the production RemoteLogger with deterministic clock/socket/task doubles."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

STUBS = {
    "Arduino.h": r'''
#pragma once
#include <string>
#include <cstdint>
#include <cstddef>
#include <cstdio>
class String {
    std::string value;
public:
    String() = default;
    String(const char* s): value(s) {}
    String(const std::string& s): value(s) {}
    String(unsigned long n): value(std::to_string(n)) {}
    String(unsigned int n): value(std::to_string(n)) {}
    String(int n): value(std::to_string(n)) {}
    size_t length() const { return value.size(); }
    bool isEmpty() const { return value.empty(); }
    const char* c_str() const { return value.c_str(); }
    void reserve(size_t n) { value.reserve(n); }
    char operator[](size_t i) const { return value[i]; }
    String& operator+=(const String& s) { value += s.value; return *this; }
    String& operator+=(char c) { value += c; return *this; }
    bool operator==(const String& s) const { return value == s.value; }
    bool startsWith(const char* s) const { return value.find(s) == 0; }
    void remove(size_t i, size_t n) { value.erase(i, n); }
    int indexOf(char c) const { auto p = value.find(c); return p == value.npos ? -1 : int(p); }
    int lastIndexOf(char c) const { auto p = value.rfind(c); return p == value.npos ? -1 : int(p); }
    String substring(size_t i) const { return value.substr(i); }
    String substring(size_t i, size_t end) const { return value.substr(i, end-i); }
    long toInt() const { return std::stol(value); }
};
extern unsigned long clockMs;
inline unsigned long millis() { return clockMs; }
struct Esp { int getFreeHeap() { return 10000; } };
extern Esp ESP;
''',
    "WiFi.h": r'''
#pragma once
#include "Arduino.h"
class IPAddress {
    uint32_t value = 0;
public:
    bool fromString(const char* text) {
        unsigned a,b,c,d;
        if (sscanf(text, "%u.%u.%u.%u", &a,&b,&c,&d) != 4) return false;
        value = (a<<24)|(b<<16)|(c<<8)|d; return true;
    }
    bool operator==(const IPAddress& b) const { return value == b.value; }
    String toString() const { return "192.0.2.1"; }
};
constexpr int WL_CONNECTED = 3;
extern int wifiStatus, connectCalls, connectTimeout, stopCalls;
extern unsigned long connectDuration;
extern bool connectResult, dnsResult;
class WiFiClient {
public:
    int connect(IPAddress, uint16_t, int32_t timeout) {
        ++connectCalls; connectTimeout = timeout;
        clockMs += connectDuration; return connectResult;
    }
    void stop() { ++stopCalls; }
    int fd() const { return 7; }
    // Deliberately no setTimeout/print/write: they must not be used here.
};
struct Wifi {
    int status() { return wifiStatus; }
    IPAddress localIP() { return IPAddress(); }
    int hostByName(const char*, IPAddress& address) {
        if (dnsResult) address.fromString("192.0.2.1");
        return dnsResult;
    }
};
extern Wifi WiFi;
''',
    "config/SensorConfig.h": r'''
#pragma once
struct SensorConfig {
    bool remoteLoggingEnabled = true;
    bool extendedRemoteLogging = true;
    char remoteLoggingUrl[128] = "http://192.0.2.1:9428/insert/jsonline";
};
''',
    "config/Config.h": '#pragma once\n#define FIRMWARE_VERSION_STRING "test-version"\n',
    "device/DeviceIdentity.h": r'''
#pragma once
#include "Arduino.h"
struct DeviceIdentity { String getDeviceId() const { return "test-device"; } };
''',
    "esp_system.h": r'''
#pragma once
enum esp_reset_reason_t { ESP_RST_PANIC, ESP_RST_INT_WDT, ESP_RST_TASK_WDT,
 ESP_RST_WDT, ESP_RST_DEEPSLEEP, ESP_RST_BROWNOUT, ESP_RST_SW, ESP_RST_EXT };
inline esp_reset_reason_t esp_reset_reason() { return ESP_RST_SW; }
''',
    "freertos/FreeRTOS.h": '#pragma once\nconstexpr int pdPASS = 1;\n',
    "freertos/task.h": r'''
#pragma once
extern void (*pendingTask)(void*);
extern void* pendingArgument;
extern bool taskCreationSucceeds;
inline int xTaskCreate(void (*task)(void*), const char*, unsigned, void* arg, int, void*) {
    if (!taskCreationSucceeds) return 0;
    pendingTask = task; pendingArgument = arg; return 1;
}
inline void vTaskDelete(void*) {}
''',
    "lwip/sockets.h": r'''
#pragma once
#include <sys/types.h>
constexpr int MSG_DONTWAIT = 0x40;
ssize_t loggerSend(int, const void*, size_t, int);
ssize_t loggerRecv(int, void*, size_t, int);
#define send loggerSend
#define recv loggerRecv
''',
}

HARNESS = r'''
#include "network/RemoteLogger.h"
#include "device/DeviceIdentity.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include <cassert>
#include <cerrno>
#include <cstring>
#include <algorithm>
#include <climits>
unsigned long clockMs = 0, connectDuration = 0;
Esp ESP;
Wifi WiFi;
int wifiStatus = WL_CONNECTED, connectCalls = 0, connectTimeout = 0, stopCalls = 0;
bool connectResult = true, dnsResult = true, taskCreationSucceeds = true;
void (*pendingTask)(void*) = nullptr;
void* pendingArgument = nullptr;
int sendMode = 0, recvMode = 0, recvCalls = 0;
size_t sendChunk = 100000;
std::string wire;
ssize_t loggerSend(int, const void* data, size_t size, int flags) {
    assert(flags == MSG_DONTWAIT);
    if (sendMode) { errno = sendMode; return -1; }
    size = std::min(size, sendChunk);
    wire.append(static_cast<const char*>(data), size); return size;
}
ssize_t loggerRecv(int, void*, size_t size, int flags) {
    assert(flags == MSG_DONTWAIT && size <= 256); ++recvCalls;
    if (recvMode == 1) return 1;
    if (recvMode == 2) return 0;
    errno = EAGAIN; return -1;
}
void completeDns() {
    assert(pendingTask);
    auto task = pendingTask; pendingTask = nullptr; task(pendingArgument);
}
int main(int argc, char** argv) {
    assert(argc == 2);
    const std::string scenario = argv[1];
    SensorConfig config;
    DeviceIdentity identity;
    RemoteLogger logger(identity);
    if (scenario.find("dns") != std::string::npos)
        std::strcpy(config.remoteLoggingUrl, "http://logs.example:9428/insert/jsonline");
    if (scenario == "rollover") clockMs = ULONG_MAX - 1000;
    logger.begin(config);
    logger.info("Test", "hello\nworld");
    logger.info("Test", "next");
    logger.update(config); // dequeue, start deadline and optional DNS task
    assert(connectCalls == 0);
    if (scenario == "dns-timeout" || scenario == "dns-url-change") {
        for (int i = 0; i < 10; ++i) logger.update(config);
        assert(clockMs == 0 && connectCalls == 0 && pendingTask);
        if (scenario == "dns-url-change") {
            std::strcpy(config.remoteLoggingUrl, "http://192.0.2.2:9428/insert/jsonline");
            logger.update(config);
        } else {
            clockMs = 1200; logger.update(config);
        }
        clockMs += 6000; logger.update(config);
        assert(connectCalls == 0); // don't launch a second task or reuse stale result
        completeDns(); logger.update(config); logger.update(config);
        if (pendingTask) completeDns();
        logger.update(config);
        assert(connectCalls == 1); return 0;
    }
    if (scenario == "dns-failure") dnsResult = false;
    if (scenario == "dns-task-failure") {
        // Finish the first lookup then fail task creation on the next request.
        dnsResult = false; completeDns(); logger.update(config);
        taskCreationSucceeds = false;
        clockMs += 5000; logger.update(config); logger.update(config);
        assert(connectCalls == 0 && pendingTask == nullptr); return 0;
    }
    if (pendingTask) completeDns();
    if (scenario == "connect-refused" || scenario == "connect-timeout" || scenario == "rollover")
        connectResult = false;
    if (scenario == "connect-timeout") connectDuration = 800;
    if (scenario == "dns-budget") clockMs = 900;
    logger.update(config); // connect
    if (scenario == "dns-budget") { assert(connectTimeout == 300); return 0; }
    if (scenario == "dns-failure") { assert(connectCalls == 0); return 0; }
    assert(connectTimeout == 800);
    if (!connectResult) {
        const unsigned long failedAt = clockMs;
        for (int attempt = 1; attempt <= 3; ++attempt) {
            clockMs += 4999; logger.update(config);
            assert(connectCalls == attempt);
            ++clockMs; logger.info("Test", "retry"); logger.update(config);
            // Requests are split across updates; even repeated errors cannot spin.
            logger.update(config); assert(connectCalls == attempt + 1);
        }
        assert((clockMs - failedAt) >= 15000);
        connectResult = true; connectDuration = 0;
        clockMs += 5000; logger.info("Test", "recovered");
        logger.update(config); logger.update(config); logger.update(config);
        assert(!wire.empty());
        return 0;
    }
    if (scenario == "write-error") sendMode = ECONNRESET;
    if (scenario == "write-stall") sendMode = EAGAIN;
    if (scenario == "partial-write") sendChunk = 7;
    if (scenario == "write-error" || scenario == "write-stall") {
        logger.update(config);
        clockMs = 1200; logger.update(config);
        clockMs = 6199; logger.update(config); assert(connectCalls == 1);
        clockMs = 6200; logger.update(config); logger.update(config);
        assert(connectCalls == 2); return 0;
    }
    for (int i = 0; i < 100; ++i) logger.update(config);
    assert(wire.find("POST /insert/jsonline HTTP/1.1\r\nHost: ") == 0);
    assert(wire.find("Content-Type: application/stream+json\r\n") != std::string::npos);
    const auto body = wire.substr(wire.find("\r\n\r\n") + 4);
    assert(wire.find("Content-Length: " + std::to_string(body.size()) + "\r\n") != std::string::npos);
    assert(body.find("\"application\":\"FermentationSensor\"") != std::string::npos);
    assert(body.find("hello\\nworld") != std::string::npos);
    if (scenario == "no-response" || scenario == "streaming-response") {
        recvMode = scenario == "streaming-response" ? 1 : 0;
        int before = recvCalls; logger.update(config); assert(recvCalls == before + 1);
        clockMs = 1200; logger.update(config);
        clockMs = 6199; logger.update(config); assert(connectCalls == 1);
        clockMs = 6200; logger.update(config); logger.update(config);
        assert(connectCalls == 2); return 0;
    }
    recvMode = 1; logger.update(config);
    recvMode = 2; logger.update(config); // complete response then peer closes
    logger.update(config);
    if (pendingTask) completeDns();
    logger.update(config);
    assert(connectCalls == 2); // success clears backoff and continues queue
}
'''


class RemoteLoggerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.directory.cleanup)
        directory = Path(cls.directory.name)
        for name, content in STUBS.items():
            path = directory / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content)
        harness = directory / "harness.cpp"
        harness.write_text(HARNESS)
        cls.executable = directory / "remote-logger"
        subprocess.run([
            "g++", "-std=c++11", "-Wall", "-Wextra", "-Werror", "-I", str(directory),
            "-I", str(ROOT / "include"), str(harness),
            str(ROOT / "src/network/RemoteLogger.cpp"), "-o", str(cls.executable),
        ], check=True)

    def run_scenario(self, name):
        subprocess.run([str(self.executable), name], check=True, timeout=5)


def add_scenario(name):
    def test(self):
        self.run_scenario(name)
    setattr(RemoteLoggerTests, "test_" + name.replace("-", "_"), test)


for scenario in (
    "reachable", "connect-refused", "connect-timeout", "no-response",
    "streaming-response", "partial-write", "write-stall", "write-error",
    "dns-reachable", "dns-timeout", "dns-failure", "dns-budget", "dns-url-change",
    "dns-task-failure", "rollover",
):
    add_scenario(scenario)


if __name__ == "__main__":
    unittest.main()
