#include "network/RemoteLogger.h"

#include "device/DeviceIdentity.h"
#include "config/Config.h"

#include <esp_system.h>
#include <time.h>

namespace {
constexpr unsigned long REQUEST_TIMEOUT_MS = 1200;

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

void RemoteLogger::begin(const SensorConfig& config)
{
    configure(config);
}

void RemoteLogger::configure(const SensorConfig& config)
{
    _enabled = config.remoteLoggingEnabled;
    _extendedLogging = config.extendedRemoteLogging;
    if (_url == String(config.remoteLoggingUrl)) return;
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
        if (_requestActive) _client.stop();
        _requestActive = false;
        return;
    }

    if (_requestActive) {
        if (millis() - _requestStartedMs >= REQUEST_TIMEOUT_MS) {
            _client.stop();
            _requestActive = false;
            _activePayload = "";
        } else if (_client.connected()) {
            while (_client.available()) _client.read();
        } else {
            _client.stop();
            _requestActive = false;
            _activePayload = "";
        }
        return;
    }

    if (_queueSize > 0) startRequest();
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

    _activePayload = payload;
    _requestActive = false;

    if (_host.isEmpty()) return;
    _client.setTimeout(800);
    if (!_client.connect(_host.c_str(), _port)) {
        _activePayload = "";
        return;
    }

    _client.print("POST ");
    _client.print(_path);
    _client.print(" HTTP/1.1\r\nHost: ");
    _client.print(_host);
    _client.print(':');
    _client.print(_port);
    _client.print("\r\nContent-Type: application/stream+json\r\nContent-Length: ");
    _client.print(payload.length());
    _client.print("\r\nConnection: close\r\n\r\n");
    _client.print(payload);

    _requestActive = true;
    _requestStartedMs = millis();
}
