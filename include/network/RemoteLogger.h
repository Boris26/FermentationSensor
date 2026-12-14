#pragma once

#include <Arduino.h>
#include <WiFi.h>
#include "config/SensorConfig.h"
#include "network/Log.h"
#include <ctime>

class DeviceIdentity;

class RemoteLogger {
public:
    explicit RemoteLogger(DeviceIdentity& identity);

    void begin(const SensorConfig& config);
    void update(const SensorConfig& config);
    void onWifiConnected();

private:
    static constexpr size_t QUEUE_CAPACITY = 16;

    struct Entry {
        const char* component = nullptr; // All component names have static storage.
        time_t timestamp = 0;
        LogLevel level = LogLevel::INFO;
        char message[Log::MESSAGE_CAPACITY];
    };

    static void publish(void* context, LogLevel level, const char* component, const char* message);
    void configure(const SensorConfig& config);
    void enqueue(LogLevel level, const char* component, const char* message);
    void startRequest();
    void advanceRequest();
    bool advanceConnection();
    void finishRequest(bool success);
    struct DnsLookup;
    static void resolveHost(void* argument);
    void parseUrl();
    static void appendJson(String& out, const char* value);

    DeviceIdentity& _identity;
    bool _enabled = false;
    bool _wifiStartupSent = false;
    bool _requestActive = false;
    unsigned long _requestStartedMs = 0;
    unsigned long _retryStartedMs = 0;
    bool _retryPending = false;
    bool _requestConnected = false;
    bool _responseReceived = false;
    size_t _writeOffset = 0;
    DnsLookup* _dnsLookup = nullptr;
    String _host;
    uint16_t _port = 9428;
    String _path;
    String _url;
    String _body;
    String _activePayload;
    LogLevel _activeLevel = LogLevel::INFO;
    int _socket = -1;
    Entry _queue[QUEUE_CAPACITY];
    uint8_t _queueSize = 0;
    uint8_t _queueHead = 0;
};
