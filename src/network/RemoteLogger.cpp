#include "network/RemoteLogger.h"

#include "device/DeviceIdentity.h"
#include "config/Config.h"

#include <esp_system.h>
#include <time.h>
#include <atomic>
#include <new>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <lwip/sockets.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace {
constexpr unsigned long REQUEST_TIMEOUT_MS = 1200;
constexpr unsigned long RETRY_BACKOFF_MS = 5000;

const char* resetReasonName(esp_reset_reason_t reason)
{
    switch (reason) {
        case ESP_RST_PANIC: return "PANIC";
        case ESP_RST_INT_WDT: return "INT_WDT";
        case ESP_RST_TASK_WDT: return "TASK_WDT";
        case ESP_RST_WDT: return "WDT";
        case ESP_RST_DEEPSLEEP: return "DEEP_SLEEP";
        case ESP_RST_BROWNOUT: return "BROWNOUT";
        case ESP_RST_SW: return "SOFTWARE";
        case ESP_RST_EXT: return "EXTERNAL_RESET";
        default: return "UNKNOWN";
    }
}
}

RemoteLogger::RemoteLogger(DeviceIdentity& identity) : _identity(identity) {}

// The task owns no logger state. Keep its argument alive even after a request
// times out: hostByName() can wait up to 16 + 15 seconds in this ESP32 core.
struct RemoteLogger::DnsLookup {
    String host;
    IPAddress address;
    std::atomic<bool> complete{false};
};

void RemoteLogger::resolveHost(void* argument)
{
    auto* lookup = static_cast<DnsLookup*>(argument);
    WiFi.hostByName(lookup->host.c_str(), lookup->address);
    lookup->complete.store(true, std::memory_order_release);
    vTaskDelete(nullptr);
}

void RemoteLogger::begin(const SensorConfig& config)
{
    Log::output().sink = publish;
    Log::output().context = this;
    configure(config);
}

void RemoteLogger::configure(const SensorConfig& config)
{
    _enabled = config.remoteLoggingEnabled;
    Log::setMinimum(config.logLevel);
    if (_url == config.remoteLoggingUrl) return;
    if (_requestActive) finishRequest(false);
    _url = config.remoteLoggingUrl;
    parseUrl();
}

void RemoteLogger::update(const SensorConfig& config)
{
    configure(config);
    if (!_enabled || WiFi.status() != WL_CONNECTED) {
        if (!_enabled) {
            _queueHead = 0;
            _queueSize = 0;
        }
        if (_requestActive) finishRequest(false);
        if (_dnsLookup && _dnsLookup->complete.load(std::memory_order_acquire)) {
            delete _dnsLookup;
            _dnsLookup = nullptr;
        }
        return;
    }

    if (_requestActive) {
        if (_activeLevel < config.logLevel) {
            finishRequest(true);
            return;
        }
        advanceRequest();
        return;
    }

    // A timed-out DNS task must finish before another lookup can be started.
    if (_dnsLookup) {
        if (!_dnsLookup->complete.load(std::memory_order_acquire)) return;
        delete _dnsLookup;
        _dnsLookup = nullptr;
    }
    if (_retryPending && millis() - _retryStartedMs < RETRY_BACKOFF_MS) return;
    while (_queueSize > 0 && _queue[_queueHead].level < config.logLevel) {
        _queueHead = (_queueHead + 1) % QUEUE_CAPACITY;
        --_queueSize;
    }
    if (_queueSize > 0) startRequest();
}

void RemoteLogger::finishRequest(bool success)
{
    if (_socket >= 0) close(_socket);
    _socket = -1;
    _requestActive = false;
    _requestConnected = false;
    _activePayload = "";
    _retryPending = !success;
    _retryStartedMs = millis();
}

void RemoteLogger::advanceRequest()
{
    const unsigned long elapsed = millis() - _requestStartedMs;
    if (elapsed >= REQUEST_TIMEOUT_MS) {
        finishRequest(false);
        return;
    }
    if (!_requestConnected) {
        if (!advanceConnection()) finishRequest(false);
        return;
    }
    if (_writeOffset < _activePayload.length()) {
        // WiFiClient::write has its own repeated one-second select waits.
        // One nonblocking send per update keeps partial writes cooperative.
        const int sent = send(_socket, _activePayload.c_str() + _writeOffset,
                              _activePayload.length() - _writeOffset, MSG_DONTWAIT);
        if (sent > 0) _writeOffset += sent;
        else if (sent == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
            finishRequest(false);
        return;
    }
    // Bound response work even if a server continuously streams data.
    char buffer[256];
    const int received = recv(_socket, buffer, sizeof(buffer), MSG_DONTWAIT);
    if (received > 0) _responseReceived = true;
    else if (received == 0) finishRequest(_responseReceived);
    else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
        finishRequest(false);
}

bool RemoteLogger::advanceConnection()
{
    if (_socket < 0) {
        IPAddress address;
        if (_dnsLookup) {
            if (!_dnsLookup->complete.load(std::memory_order_acquire)) return true;
            address = _dnsLookup->address;
            delete _dnsLookup;
            _dnsLookup = nullptr;
        } else {
            address.fromString(_host.c_str());
        }
        if (address == IPAddress()) return false;
        _socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (_socket < 0 || fcntl(_socket, F_SETFL, O_NONBLOCK) < 0) return false;
        sockaddr_in remote = {};
        remote.sin_family = AF_INET;
        remote.sin_port = htons(_port);
        remote.sin_addr.s_addr = static_cast<uint32_t>(address);
        _requestConnected = connect(_socket, reinterpret_cast<sockaddr*>(&remote), sizeof(remote)) == 0;
        return _requestConnected || errno == EINPROGRESS;
    }

    fd_set writable;
    FD_ZERO(&writable);
    FD_SET(_socket, &writable);
    timeval poll = {};
    const int ready = select(_socket + 1, nullptr, &writable, nullptr, &poll);
    if (ready <= 0) return ready == 0 || errno == EINTR;
    int error = 0;
    socklen_t size = sizeof(error);
    _requestConnected = getsockopt(_socket, SOL_SOCKET, SO_ERROR, &error, &size) == 0 && error == 0;
    return _requestConnected;
}

void RemoteLogger::parseUrl()
{
    _host = "";
    _path = "/insert/jsonline";
    _port = 9428;

    String rest = _url;
    if (!rest.startsWith("http://")) return;
    rest.remove(0, 7);

    int slash = rest.indexOf('/');
    String authority = slash >= 0 ? rest.substring(0, slash) : rest;
    if (slash >= 0) _path = rest.substring(slash);

    int colon = authority.lastIndexOf(':');
    if (colon >= 0) {
        _host = authority.substring(0, colon);
        _port = static_cast<uint16_t>(authority.substring(colon + 1).toInt());
        if (_port == 0) _port = 9428;
    } else {
        _host = authority;
    }
}

void RemoteLogger::onWifiConnected()
{
    if (_wifiStartupSent || !_enabled) return;
    _wifiStartupSent = true;

    LOG(INFO, "System", "SYSTEM_START firmwareVersion=%s deviceId=%s resetReason=%s ipAddress=%s availableHeap=%u",
        FIRMWARE_VERSION_STRING, _identity.getDeviceId().c_str(), resetReasonName(esp_reset_reason()),
        WiFi.localIP().toString().c_str(), static_cast<unsigned>(ESP.getFreeHeap()));
}

void RemoteLogger::publish(void* context, LogLevel level, const char* component, const char* message)
{
#ifdef ARDUINO
    char line[Log::MESSAGE_CAPACITY + 64];
    int length = snprintf(line, sizeof(line), "[%s] [%s] %.*s\n", logLevelName(level), component,
                          static_cast<int>(Log::MESSAGE_CAPACITY - 1), message);
    if (length > 0 && length < static_cast<int>(sizeof(line)) &&
        Serial && Serial.availableForWrite() >= length) {
        for (int i = 0; i < length - 1; ++i) {
            if (static_cast<unsigned char>(line[i]) < 32) line[i] = ' ';
        }
        Serial.write(reinterpret_cast<const uint8_t*>(line), length);
    }
#endif
    static_cast<RemoteLogger*>(context)->enqueue(level, component, message);
}

void RemoteLogger::enqueue(LogLevel level, const char* component, const char* message)
{
    if (!_enabled) return;
    // Keep room for state changes even during a burst of wire diagnostics.
    if (level == LogLevel::DEBUG && _queueSize >= QUEUE_CAPACITY / 2) return;
    if (_queueSize >= QUEUE_CAPACITY) {
        _queueHead = (_queueHead + 1) % QUEUE_CAPACITY;
        --_queueSize;
    }

    Entry& entry = _queue[(_queueHead + _queueSize) % QUEUE_CAPACITY];
    entry.level = level;
    entry.component = component;
    entry.timestamp = time(nullptr);
    snprintf(entry.message, sizeof(entry.message), "%s", message);
    ++_queueSize;
}

void RemoteLogger::appendJson(String& out, const char* value)
{
    for (const auto* c = reinterpret_cast<const unsigned char*>(value); *c; ++c) {
        if (*c < 32) {
            char escaped[7];
            snprintf(escaped, sizeof(escaped), "\\u%04x", static_cast<unsigned>(*c));
            out += escaped;
        } else {
            if (*c == '\\' || *c == '"') out += '\\';
            out += static_cast<char>(*c);
        }
    }
}

void RemoteLogger::startRequest()
{
    const Entry& entry = _queue[_queueHead];
    _activeLevel = entry.level;

    String& payload = _body;
    payload.reserve(256 + strlen(entry.message));
    payload = "{\"application\":\"FermentationSensor\",\"version\":\"";
    appendJson(payload, FIRMWARE_VERSION_STRING);
    payload += "\",\"deviceId\":\"";
    appendJson(payload, _identity.getDeviceId().c_str());
    payload += "\",\"level\":\"";
    payload += logLevelName(entry.level);
    payload += "\",\"component\":\"";
    appendJson(payload, entry.component);
    struct tm utc;
    if (entry.timestamp >= 1577836800 && gmtime_r(&entry.timestamp, &utc)) {
        char timestamp[21];
        strftime(timestamp, sizeof(timestamp), "%Y-%m-%dT%H:%M:%SZ", &utc);
        payload += "\",\"_time\":\"";
        payload += timestamp;
    }
    payload += "\",\"_msg\":\"";
    appendJson(payload, entry.message);
    payload += "\"}\n";

    _queueHead = (_queueHead + 1) % QUEUE_CAPACITY;
    --_queueSize;

    if (_host.isEmpty()) {
        finishRequest(false);
        return;
    }

    _activePayload = "POST ";
    _activePayload += _path;
    _activePayload += " HTTP/1.1\r\nHost: ";
    _activePayload += _host;
    _activePayload += ':';
    _activePayload += String(_port);
    _activePayload += "\r\nContent-Type: application/stream+json\r\nContent-Length: ";
    _activePayload += String(payload.length());
    _activePayload += "\r\nConnection: close\r\n\r\n";
    _activePayload += payload;

    _requestActive = true;
    _requestStartedMs = millis();
    _requestConnected = false;
    _responseReceived = false;
    _writeOffset = 0;

    IPAddress address;
    if (!address.fromString(_host.c_str())) {
        _dnsLookup = new (std::nothrow) DnsLookup;
        if (!_dnsLookup) {
            finishRequest(false);
            return;
        }
        _dnsLookup->host = _host;
        if (xTaskCreate(resolveHost, "logger-dns", 4096, _dnsLookup, 1, nullptr) != pdPASS) {
            delete _dnsLookup;
            _dnsLookup = nullptr;
            finishRequest(false);
        }
    }
}
