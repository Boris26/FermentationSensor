#pragma once

#include <Arduino.h>
#include <WiFi.h>
#include "config/SensorConfig.h"

class DeviceIdentity;

class RemoteLogger {
public:
    explicit RemoteLogger(DeviceIdentity& identity);

    void begin(const SensorConfig& config);
    void update(const SensorConfig& config);
    void onWifiConnected();

    void error(const char* component, const char* message);
    void critical(const char* component, const char* message);

private:
    static constexpr size_t QUEUE_CAPACITY = 6;
    static constexpr unsigned long ERROR_COOLDOWN_MS = 60000;

    struct Entry {
        String level;
        String component;
        String message;
    };

    void configure(const SensorConfig& config);
    void enqueue(const char* level, const char* component, const char* message);
    void sendNext();
    void startRequest();
    void parseUrl();
    String escapeJson(const String& value) const;
    String utcTime() const;

    DeviceIdentity& _identity;
    bool _enabled = false;
    bool _wifiStartupSent = false;
    bool _requestActive = false;
    unsigned long _requestStartedMs = 0;
    unsigned long _lastErrorAtMs = 0;
    String _lastErrorKey;

    Entry _queue[QUEUE_CAPACITY];
    uint8_t _queueSize = 0;
    uint8_t _queueHead = 0;

    String _host;
    uint16_t _port = 9428;
    String _path;
    String _url;
    String _activePayload;
    WiFiClient _client;
};
