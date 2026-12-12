#pragma once

#include <Arduino.h>
#include <WiFi.h>
#include <ArduinoHttpClient.h>

#include "device/DeviceIdentity.h"
#include "network/GatewayEndpoint.h"
#include "network/MeasurementOutbox.h"
#include "control/TemperatureControlState.h"

enum class MeasurementState;

class ServerClient
{
public:
    explicit ServerClient(
        DeviceIdentity& deviceIdentity
    );
    ~ServerClient();

    void begin(
        const GatewayEndpoint& endpoint
    );

    void update();

    bool isConnected() const;

    bool isRegistered() const;

    const String& finishedBeerId() const;

    const GatewayEndpoint& endpoint() const;

    void onNetworkDisconnected();

    void stop();
    void requestReconnect();

    uint8_t failedConnectionCycles() const;
    unsigned long currentReconnectDelayMs() const { return _reconnectIntervalMs; }

    bool sendMeasurement(const OutboxEntry& measurement, uint32_t nowMs, const String& requestId = "");
    bool sendMeasurementState(MeasurementState state);

    bool takeMeasurementAcknowledgement(uint32_t& sequence);
    bool takeRegistrationEstablished();
    bool takeStopMeasurementRequest();
    bool sendStopMeasurementAck();
    bool takeMeasurementAssignment(String& beerId);
    bool assignFinishedBeerContext(const String& beerId);
    bool sendAssignMeasurementAck(const String& beerId);
    bool takeTemperatureRequest(String& requestId);
    bool takeTemperatureControlState(TemperatureControlState& state);
    void clearTemperatureControlState();
    bool sendTemperatureRequestSupport();
    bool sendTemperatureRequestError(const String& requestId, const char* error);
    void clearFinishedBeerContext();

    static bool isSafeFinishedBeerId(const String& beerId);


private:
    class GatewayWiFiClient : public WiFiClient
    {
    public:
        size_t write(uint8_t value) override;
        size_t write(const uint8_t* data, size_t size) override;
        void beginFrame(uint8_t* frame, size_t capacity);
        size_t endFrame();

    private:
        uint8_t* _frame = nullptr;
        size_t _frameCapacity = 0;
        size_t _frameSize = 0;
    };

    void connect();

    void disconnect(const char* reason);
    void destroySocketClient();
    void printDisconnectDiagnostics(const char* reason) const;

    void sendRegistration();

    bool sendTextMessage(
        const String& message,
        const char* description,
        bool nonBlocking = false
    );
    bool endMessageNonBlocking();

    void handleIncomingMessages();

    void handleMessage(
        const String& message
    );

    bool parseMessageType(
        const String& message,
        String& type
    ) const;

    bool parseMeasurementAcknowledgement(
        const String& message,
        uint32_t& sequence
    ) const;

    bool parseStringField(
        const String& message,
        const char* field,
        String& value
    ) const;

    bool parseTemperatureControlState(const String& message, TemperatureControlState& state) const;


    DeviceIdentity& _deviceIdentity;

    GatewayWiFiClient _wifiClient;

    WebSocketClient* _webSocketClient =
        nullptr;

    GatewayEndpoint _endpoint;


    bool _configured = false;

    bool _connected = false;

    bool _registered = false;
    bool _registrationEstablished = false;
    String _finishedBeerId;
    bool _hasMeasurementAcknowledgement = false;
    uint32_t _measurementAcknowledgementSequence = 0;
    uint8_t _pendingStopMeasurementRequests = 0;
    bool _hasPendingMeasurementAssignment = false;
    String _pendingMeasurementAssignment;
    String _pendingTemperatureRequest;
    String _lastTemperatureRequest;

    uint8_t _failedConnectionCycles = 0;


    unsigned long _lastConnectionAttemptMs = 0;

    unsigned long _registrationSentMs = 0;
    unsigned long _connectedAtMs = 0;
    unsigned long _lastRxMs = 0;
    unsigned long _lastTxMs = 0;

    unsigned long _reconnectIntervalMs =
        INITIAL_RECONNECT_INTERVAL_MS;


    static constexpr unsigned long
        INITIAL_RECONNECT_INTERVAL_MS = 1000;

    static constexpr uint8_t
        SOCKET_RECREATE_FAILURE_INTERVAL = 3;

    static constexpr unsigned long
        REGISTRATION_TIMEOUT_MS = 7500;

    static constexpr size_t
        MAX_WEBSOCKET_MESSAGE_SIZE = WS_TX_BUFFER_SIZE;

    bool _hasPendingTemperatureControlState = false;
    TemperatureControlState _pendingTemperatureControlState;
    uint32_t _latestTemperatureControlSequence = 0;
    bool _hasTemperatureControlSequence = false;
};
