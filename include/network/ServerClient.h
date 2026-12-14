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
    uint32_t connectionGeneration() const { return _connectionGeneration; }

    const String& finishedBeerId() const;
    const String& assignmentId() const { return _assignmentId; }
    bool measurementProtocolV2() const { return _measurementProtocolV2; }

    const GatewayEndpoint& endpoint() const;

    void onNetworkDisconnected();

    void stop();
    void requestReconnect();

    uint8_t failedConnectionCycles() const;
    unsigned long currentReconnectDelayMs() const { return _reconnectIntervalMs; }

    bool sendMeasurement(const OutboxEntry& measurement, uint32_t nowMs, const String& requestId = "");
    bool sendMeasurementState(MeasurementState state);

    bool takeMeasurementAcknowledgement(uint32_t& sequence, String* assignmentId = nullptr);
    bool takeMeasurementRejection(uint32_t& sequence, String& assignmentId, String& code);
    void recordMeasurementRejection(uint32_t sequence, const String& code);
    uint32_t rejectedMeasurementCount() const { return _rejectedMeasurementCount; }
    uint32_t lastRejectedSequence() const { return _lastRejectedSequence; }
    const String& lastRejectionCode() const { return _lastRejectionCode; }
    bool takeRegistrationEstablished();
    bool takeStopMeasurementRequest();
    bool sendStopMeasurementAck();
    bool takeMeasurementAssignment(String& beerId, bool& acknowledgementRequired, String* assignmentId = nullptr);
    bool assignFinishedBeerContext(const String& beerId, const String& assignmentId = "");
    bool sendAssignMeasurementAck(const String& beerId, const String& assignmentId = "");
    bool takeTemperatureRequest(String& requestId, String* assignmentId = nullptr);
    bool takeTemperatureControlState(TemperatureControlState& state);
    void clearTemperatureControlState();
    bool sendTemperatureRequestSupport();
    bool sendTemperatureRequestError(const String& requestId, const char* error);
    void clearFinishedBeerContext();

    static bool isSafeFinishedBeerId(const String& beerId);
    static bool isSafeAssignmentId(const String& assignmentId);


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

    bool _invalidMessageLogged = false;
    unsigned long _lastInvalidMessageMs = 0;
    void logInvalidMessage(const char* reason);
    void handleMessage(
        const String& message
    );

    void queueMeasurementAssignment(const String& beerId, bool acknowledgementRequired, const String& assignmentId = "");


    DeviceIdentity& _deviceIdentity;

    GatewayWiFiClient _wifiClient;

    WebSocketClient* _webSocketClient =
        nullptr;

    GatewayEndpoint _endpoint;


    bool _configured = false;

    bool _connected = false;

    bool _registered = false;
    uint32_t _connectionGeneration = 0;
    bool _registrationEstablished = false;
    String _finishedBeerId;
    String _assignmentId;
    bool _measurementProtocolV2 = false;
    String _measurementAcknowledgementAssignmentId;
    bool _hasMeasurementRejection = false;
    uint32_t _measurementRejectionSequence = 0;
    String _measurementRejectionAssignmentId;
    String _measurementRejectionCode;
    uint32_t _rejectedMeasurementCount = 0;
    uint32_t _lastRejectedSequence = 0;
    String _lastRejectionCode;
    bool _hasMeasurementAcknowledgement = false;
    uint32_t _measurementAcknowledgementSequence = 0;
    uint8_t _pendingStopMeasurementRequests = 0;
    bool _hasPendingMeasurementAssignment = false;
    String _pendingMeasurementAssignment;
    String _pendingAssignmentId;
    bool _assignmentAcknowledgementRequired = false;
    String _pendingTemperatureRequest;
    String _pendingTemperatureRequestAssignmentId;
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
