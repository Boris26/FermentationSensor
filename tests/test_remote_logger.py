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
    explicit operator uint32_t() const { return value; }
    bool operator==(const IPAddress& b) const { return value == b.value; }
    String toString() const { return "192.0.2.1"; }
};
constexpr int WL_CONNECTED = 3;
extern int wifiStatus;
extern bool dnsResult;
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
#include "config/LogLevel.h"
struct SensorConfig {
    bool remoteLoggingEnabled = true;
    LogLevel logLevel = LogLevel::INFO;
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
#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>
int loggerSocket(int, int, int);
int loggerFcntl(int, int, int);
int loggerConnect(int, const sockaddr*, socklen_t);
int loggerSelect(int, fd_set*, fd_set*, fd_set*, timeval*);
int loggerGetsockopt(int, int, int, void*, socklen_t*);
int loggerClose(int);
#define socket loggerSocket
#define fcntl loggerFcntl
#define connect loggerConnect
#define select loggerSelect
#define getsockopt loggerGetsockopt
#define close loggerClose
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
unsigned long clockMs = 0;
Esp ESP;
Wifi WiFi;
extern "C" time_t time(time_t* out) noexcept { if (out) *out = 1800000000; return 1800000000; }
int wifiStatus = WL_CONNECTED, connectCalls = 0, pollCalls = 0;
bool connectResult = true, connecting = false, connectReady = false, dnsResult = true, taskCreationSucceeds = true;
void (*pendingTask)(void*) = nullptr;
void* pendingArgument = nullptr;
int sendMode = 0, recvMode = 0, recvCalls = 0;
size_t sendChunk = 100000;
std::string wire;
int loggerSocket(int domain, int type, int protocol) {
    assert(domain == AF_INET && type == SOCK_STREAM && protocol == IPPROTO_TCP);
    return 7;
}
int loggerFcntl(int fd, int command, int flags) {
    assert(fd == 7 && command == F_SETFL && flags == O_NONBLOCK);
    return 0;
}
int loggerConnect(int fd, const sockaddr* address, socklen_t size) {
    assert(fd == 7 && address->sa_family == AF_INET && size == sizeof(sockaddr_in));
    ++connectCalls;
    if (connecting) { errno = EINPROGRESS; return -1; }
    errno = ECONNREFUSED;
    return connectResult ? 0 : -1;
}
int loggerSelect(int count, fd_set*, fd_set* writable, fd_set*, timeval* timeout) {
    assert(count == 8 && FD_ISSET(7, writable));
    assert(timeout->tv_sec == 0 && timeout->tv_usec == 0);
    ++pollCalls;
    return connectReady ? 1 : 0;
}
int loggerGetsockopt(int fd, int level, int name, void* value, socklen_t* size) {
    assert(fd == 7 && level == SOL_SOCKET && name == SO_ERROR && *size == sizeof(int));
    *static_cast<int*>(value) = connectResult ? 0 : ECONNREFUSED;
    return 0;
}
int loggerClose(int fd) { assert(fd == 7); return 0; }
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
    if (scenario == "levels") {
        int formatted = 0;
        LOG(DEBUG, "WebSocket", "debug %d", ++formatted);
        assert(formatted == 0);
        config.logLevel = LogLevel::DEBUG;
        logger.update(config);
        LOG(DEBUG, "WebSocket", "wire=%d", ++formatted);
        assert(formatted == 1);
        config.logLevel = LogLevel::WARN;
        logger.update(config); // drop the queued DEBUG entry
        LOG(INFO, "TemperatureController", "hidden");
        LOG(WARN, "WiFi", "connection lost");
        logger.update(config); logger.update(config); logger.update(config);
        const auto body = wire.substr(wire.find("\r\n\r\n") + 4);
        assert(body.find("\"level\":\"WARN\"") != std::string::npos);
        assert(body.find("\"component\":\"WiFi\"") != std::string::npos);
        assert(body.find("connection lost") != std::string::npos);
        assert(body.find("wire=") == std::string::npos && body.find("hidden") == std::string::npos);
        return 0;
    }
    LOG(INFO, "Test", "hello\nworld");
    LOG(INFO, "Test", "next");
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
    if (scenario == "connect-refused" || scenario == "rollover" || scenario == "async-refused")
        connectResult = false;
    connecting = scenario == "connect-timeout" || scenario == "async-ready" || scenario == "async-refused";
    if (scenario == "dns-budget") clockMs = 1200;
    logger.update(config);
    if (scenario == "dns-budget" || scenario == "dns-failure") { assert(connectCalls == 0); return 0; }
    assert(connectCalls == 1);
    if (connecting) {
        logger.update(config);
        assert(pollCalls == 1 && clockMs == 0 && wire.empty());
        if (scenario == "connect-timeout") {
            clockMs = 1200; logger.update(config);
            clockMs = 6199; logger.update(config); assert(connectCalls == 1);
            clockMs = 6200; logger.update(config); logger.update(config);
            assert(connectCalls == 2);
            return 0;
        }
        connectReady = true;
        logger.update(config);
        connecting = false;
    }
    if (!connectResult) {
        const unsigned long failedAt = clockMs;
        for (int attempt = 1; attempt <= 3; ++attempt) {
            clockMs += 4999; logger.update(config);
            assert(connectCalls == attempt);
            ++clockMs; LOG(INFO, "Test", "retry"); logger.update(config);
            // Requests are split across updates; even repeated errors cannot spin.
            logger.update(config); assert(connectCalls == attempt + 1);
        }
        assert((clockMs - failedAt) >= 15000);
        connectResult = true;
        clockMs += 5000; LOG(INFO, "Test", "recovered");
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
    assert(body.find("\"version\":\"test-version\"") != std::string::npos);
    assert(body.find("\"deviceId\":\"test-device\"") != std::string::npos);
    assert(body.find("\"component\":\"Test\"") != std::string::npos);
    assert(body.find("\"_time\":\"") != std::string::npos);
    assert(body.back() == '\n');
    assert(body.find("hello\\u000aworld") != std::string::npos);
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
    "dns-task-failure", "rollover", "async-ready", "async-refused", "levels",
):
    add_scenario(scenario)


if __name__ == "__main__":
    unittest.main()
