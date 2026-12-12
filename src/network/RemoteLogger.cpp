#include "network/RemoteLogger.h"

#include "device/DeviceIdentity.h"
#include "config/Config.h"

#include <esp_system.h>
#include <time.h>
#include <atomic>
#include <new>
#include <errno.h>
#include <lwip/sockets.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace {
constexpr unsigned long REQUEST_TIMEOUT_MS = 1200;
constexpr int32_t CONNECT_TIMEOUT_MS = 800;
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
    configure(config);
}

void RemoteLogger::configure(const SensorConfig& config)
{
    _enabled = config.remoteLoggingEnabled;
    _extendedLogging = config.extendedRemoteLogging;
    if (_url == String(config.remoteLoggingUrl)) return;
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
    if (_queueSize > 0) startRequest();
}

void RemoteLogger::finishRequest(bool success)
{
    _client.stop();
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
        IPAddress address;
        if (_dnsLookup) {
            if (!_dnsLookup->complete.load(std::memory_order_acquire)) return;
            address = _dnsLookup->address;
            delete _dnsLookup;
            _dnsLookup = nullptr;
        } else {
            address.fromString(_host.c_str());
        }
        // The IP overload avoids synchronous DNS. Unlike setTimeout(seconds),
        // the third connect argument is explicitly in milliseconds.
        const int32_t remaining = REQUEST_TIMEOUT_MS - elapsed;
        const int32_t timeout = remaining < CONNECT_TIMEOUT_MS ? remaining : CONNECT_TIMEOUT_MS;
        if (address == IPAddress() || !_client.connect(address, _port, timeout)) {
            finishRequest(false);
            return;
        }
        _requestConnected = true;
        return;
    }
    if (_writeOffset < _activePayload.length()) {
        // WiFiClient::write has its own repeated one-second select waits.
        // One nonblocking send per update keeps partial writes cooperative.
        const int sent = send(_client.fd(), _activePayload.c_str() + _writeOffset,
                              _activePayload.length() - _writeOffset, MSG_DONTWAIT);
        if (sent > 0) _writeOffset += sent;
        else if (sent == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
            finishRequest(false);
        return;
    }
    // Bound response work even if a server continuously streams data.
    char buffer[256];
    const int received = recv(_client.fd(), buffer, sizeof(buffer), MSG_DONTWAIT);
    if (received > 0) _responseReceived = true;
    else if (received == 0) finishRequest(_responseReceived);
    else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
        finishRequest(false);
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

    String message;
    message.reserve(220);
    message = "SYSTEM_START firmwareVersion=";
    message += FIRMWARE_VERSION_STRING;
    message += " deviceId=";
    message += _identity.getDeviceId();
    message += " resetReason=";
    message += resetReasonName(esp_reset_reason());
    message += " ipAddress=";
    message += WiFi.localIP().toString();
    message += " availableHeap=";
    message += String(ESP.getFreeHeap());

    Entry entry;
    entry.level = "INFO";
    entry.component = "System";
    entry.message = message;

    if (_queueSize < QUEUE_CAPACITY) {
        const uint8_t pos = (_queueHead + _queueSize) % QUEUE_CAPACITY;
        _queue[pos] = entry;
        ++_queueSize;
    }
}

void RemoteLogger::debug(const char* component, const char* message)
{
    enqueue("DEBUG", component, message);
}

void RemoteLogger::info(const char* component, const char* message)
{
    enqueue("INFO", component, message);
}

void RemoteLogger::warning(const char* component, const char* message)
{
    enqueue("WARNING", component, message);
}

void RemoteLogger::error(const char* component, const char* message)
{
    enqueue("ERROR", component, message);
}

void RemoteLogger::critical(const char* component, const char* message)
{
    enqueue("CRITICAL", component, message);
}

void RemoteLogger::debugSerialLine(const char* component, const char* message)
{
    if (_extendedLogging) enqueue("DEBUG", component, message);
}

void RemoteLogger::enqueue(const char* level, const char* component, const char* message)
{
    if (!_enabled || level == nullptr || component == nullptr || message == nullptr) return;

    if (_queueSize >= QUEUE_CAPACITY) {
        _queue[_queueHead] = Entry();
        _queueHead = (_queueHead + 1) % QUEUE_CAPACITY;
        --_queueSize;
    }

    const uint8_t pos = (_queueHead + _queueSize) % QUEUE_CAPACITY;
    _queue[pos].level = level;
    _queue[pos].component = component;
    _queue[pos].message = message;
    ++_queueSize;
}

String RemoteLogger::escapeJson(const String& value) const
{
    String out;
    out.reserve(value.length() + 16);
    for (size_t i = 0; i < value.length(); ++i) {
        const char c = value[i];
        if (c == '\\' || c == '"') out += '\\';
        if (c == '\r') { out += "\\r"; continue; }
        if (c == '\n') { out += "\\n"; continue; }
        out += c;
    }
    return out;
}

String RemoteLogger::utcTime() const
{
    time_t now = time(nullptr);
    if (now < 1577836800) return "";

    struct tm utc;
    if (gmtime_r(&now, &utc) == nullptr) return "";
    char buffer[21];
    strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &utc);
    return String(buffer);
}

void RemoteLogger::startRequest()
{
    const Entry& entry = _queue[_queueHead];

    String payload;
    payload.reserve(384);
    payload = "{\"application\":\"FermentationSensor\",\"version\":\"";
    payload += escapeJson(FIRMWARE_VERSION_STRING);
    payload += "\",\"deviceId\":\"";
    payload += escapeJson(_identity.getDeviceId());
    payload += "\",\"level\":\"";
    payload += escapeJson(entry.level);
    payload += "\",\"component\":\"";
    payload += escapeJson(entry.component);

    const String time = utcTime();
    if (!time.isEmpty()) {
        payload += "\",\"_time\":\"";
        payload += escapeJson(time);
    }
    payload += "\",\"_msg\":\"";
    payload += escapeJson(entry.message);
    payload += "\"}";

    _queue[_queueHead] = Entry();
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
