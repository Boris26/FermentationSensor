#include "network/ServerClient.h"
#include "network/BoundedJson.h"
#include "config/Config.h"
#include "session/MeasurementSession.h"
#include <errno.h>
#include <lwip/sockets.h>
#include <string.h>
#include <cmath>
#include <cstdlib>

namespace
{
constexpr unsigned long RECONNECT_BACKOFF_MS[] = {1000, 2000, 5000, 10000, 30000};

unsigned long reconnectDelay(uint8_t failures)
{
    const size_t count = sizeof(RECONNECT_BACKOFF_MS) / sizeof(RECONNECT_BACKOFF_MS[0]);
    size_t index = failures == 0 ? 0 : failures - 1;
    if (index >= count) index = count - 1;
    return RECONNECT_BACKOFF_MS[index];
}

bool isCanonicalRequestId(const String& requestId)
{
    if (requestId.length() != 36) return false;
    for (size_t i = 0; i < requestId.length(); ++i) {
        const char character = requestId[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (character != '-') return false;
        } else if (!(character >= '0' && character <= '9') &&
                   !(character >= 'a' && character <= 'f')) {
            return false;
        }
    }
    return true;
}
}

size_t ServerClient::GatewayWiFiClient::write(uint8_t value)
{
    return write(&value, 1);
}

size_t ServerClient::GatewayWiFiClient::write(const uint8_t* data, size_t size)
{
    if (_frame == nullptr) return WiFiClient::write(data, size);
    if (size > _frameCapacity - _frameSize) return 0;
    memcpy(_frame + _frameSize, data, size);
    _frameSize += size;
    return size;
}

void ServerClient::GatewayWiFiClient::beginFrame(uint8_t* frame, size_t capacity)
{
    _frame = frame;
    _frameCapacity = capacity;
    _frameSize = 0;
}

size_t ServerClient::GatewayWiFiClient::endFrame()
{
    _frame = nullptr;
    return _frameSize;
}

ServerClient::ServerClient(
    DeviceIdentity& deviceIdentity
)
    : _deviceIdentity(deviceIdentity)
{
}

ServerClient::~ServerClient()
{
    disconnect("client destruction");
    destroySocketClient();
}


void ServerClient::begin(
    const GatewayEndpoint& endpoint
)
{
    if (!endpoint.isValid()) {
        Serial.println(
            "ServerClient: no valid server configuration."
        );

        return;
    }


    if (_configured) {
        disconnect("endpoint reconfiguration");
        destroySocketClient();
    }

    _endpoint = endpoint;

    _configured = true;

    _connected = false;

    _registered = false;
    _registrationEstablished = false;

    _failedConnectionCycles = 0;

    _reconnectIntervalMs = INITIAL_RECONNECT_INTERVAL_MS;


    Serial.print(
        "ServerClient: configured for ws://"
    );

    Serial.print(
        _endpoint.address
    );

    Serial.print(
        ":"
    );

    Serial.print(
        _endpoint.port
    );

    Serial.println(
        _endpoint.path
    );


    connect();
}


void ServerClient::update()
{
    if (!_configured) {
        return;
    }


    if (!_connected) {
        const unsigned long now =
            millis();


        if (
            now - _lastConnectionAttemptMs >=
            _reconnectIntervalMs
        ) {
            connect();
        }


        return;
    }


    if (
        _webSocketClient == nullptr ||
        !_webSocketClient->connected()
    ) {
        if (_failedConnectionCycles < 255) ++_failedConnectionCycles;
        disconnect("underlying TCP/WebSocket not connected");
        Serial.print('['); Serial.print(millis());
        Serial.print(" ms] WS_RECONNECT_SCHEDULED delay=");
        Serial.println(_reconnectIntervalMs);

        return;
    }


    handleIncomingMessages();


    if (
        _connected &&
        !_registered &&
        millis() - _registrationSentMs >=
            REGISTRATION_TIMEOUT_MS
    ) {
        Serial.println(
            "ServerClient: registration ACK timed out."
        );

        if (_failedConnectionCycles < 255) ++_failedConnectionCycles;
        disconnect("registration ACK timeout");
    }
}


bool ServerClient::isConnected() const
{
    return _connected;
}


bool ServerClient::isRegistered() const
{
    return _registered;
}

bool ServerClient::takeRegistrationEstablished()
{
    if (!_registrationEstablished) return false;
    _registrationEstablished = false;
    return true;
}

const String& ServerClient::finishedBeerId() const
{
    return _finishedBeerId;
}

bool ServerClient::takeStopMeasurementRequest()
{
    if (_pendingStopMeasurementRequests == 0) return false;
    --_pendingStopMeasurementRequests;
    return true;
}

bool ServerClient::sendStopMeasurementAck()
{
    return sendTextMessage(
        "{\"type\":\"STOP_MEASUREMENT_ACK\"}", "measurement stop ACK"
    );
}

void ServerClient::queueMeasurementAssignment(const String& beerId, bool acknowledgementRequired)
{
    _pendingMeasurementAssignment = beerId;
    _assignmentAcknowledgementRequired = acknowledgementRequired;
    _hasPendingMeasurementAssignment = true;
}

bool ServerClient::takeMeasurementAssignment(String& beerId, bool& acknowledgementRequired)
{
    if (!_hasPendingMeasurementAssignment) return false;
    beerId = _pendingMeasurementAssignment;
    acknowledgementRequired = _assignmentAcknowledgementRequired;
    _pendingMeasurementAssignment = "";
    _hasPendingMeasurementAssignment = false;
    return true;
}

bool ServerClient::assignFinishedBeerContext(const String& beerId)
{
    if (!isSafeFinishedBeerId(beerId)) return false;
    _finishedBeerId = beerId;
    return true;
}

bool ServerClient::sendAssignMeasurementAck(const String& beerId)
{
    if (!isSafeFinishedBeerId(beerId)) return false;
    return sendTextMessage(
        String("{\"type\":\"ASSIGN_MEASUREMENT_ACK\",\"beerId\":\"") +
            beerId + "\"}",
        "measurement assignment ACK"
    );
}

bool ServerClient::takeTemperatureRequest(String& requestId)
{
    if (_pendingTemperatureRequest.isEmpty()) return false;
    requestId = _pendingTemperatureRequest;
    _pendingTemperatureRequest = "";
    return true;
}

bool ServerClient::sendTemperatureRequestSupport()
{
    return sendTextMessage(
        String("{\"type\":\"TEMPERATURE_REQUEST_SUPPORTED\",\"deviceId\":\"") +
            _deviceIdentity.getDeviceId() + "\"}",
        "temperature request support", true
    );
}

bool ServerClient::sendTemperatureRequestError(const String& requestId, const char* error)
{
    return sendTextMessage(
        String("{\"type\":\"TEMPERATURE_MEASUREMENT_FAILED\",\"deviceId\":\"") +
            _deviceIdentity.getDeviceId() + "\",\"requestId\":\"" + requestId +
            "\",\"error\":\"" + error + "\"}",
        "temperature request error", true
    );
}

void ServerClient::clearFinishedBeerContext()
{
    _finishedBeerId = "";
    _hasMeasurementAcknowledgement = false;
    _pendingTemperatureControlState = TemperatureControlState{};
    _hasPendingTemperatureControlState = false;
}

const GatewayEndpoint& ServerClient::endpoint() const
{
    return _endpoint;
}


void ServerClient::onNetworkDisconnected()
{
    _reconnectIntervalMs =
        INITIAL_RECONNECT_INTERVAL_MS;

    if (
        !_connected &&
        !_registered
    ) {
        return;
    }

    Serial.println(
        "ServerClient: WiFi connection lost."
    );

    disconnect("WiFi disconnected");
}

void ServerClient::stop()
{
    disconnect("client stopped");
    destroySocketClient();
    _configured = false;
    _failedConnectionCycles = 0;
}

void ServerClient::requestReconnect()
{
    if (!_configured) return;
    disconnect("reconnect explicitly requested");
    _lastConnectionAttemptMs = millis() - _reconnectIntervalMs;
    Serial.print('['); Serial.print(millis());
    Serial.println(" ms] WS_RECONNECT_SCHEDULED delay=0");
}

uint8_t ServerClient::failedConnectionCycles() const
{
    return _failedConnectionCycles;
}


void ServerClient::connect()
{
    if (!_configured) {
        return;
    }


    _lastConnectionAttemptMs =
        millis();


    // Reusing a client is cheap for transient failures. Periodically destroy the
    // complete WebSocket/TCP stack so stale library state cannot survive forever.
    if (_failedConnectionCycles > 0 &&
        _failedConnectionCycles % SOCKET_RECREATE_FAILURE_INTERVAL == 0) {
        Serial.println("ServerClient: recreating WebSocket and TCP clients.");
        destroySocketClient();
    }

    if (_webSocketClient == nullptr) {
        _webSocketClient =
            new WebSocketClient(
                _wifiClient,
                _endpoint.address.c_str(),
                _endpoint.port
            );


        if (_webSocketClient == nullptr) {
            Serial.println(
                "ServerClient: failed to allocate WebSocket client."
            );

            _connected = false;
            _registered = false;

            return;
        }
    }
    else {
        _webSocketClient->stop();
    }


    _wifiClient.stop();


    Serial.print('['); Serial.print(millis());
    Serial.print(" ms] WS_CONNECT_ATTEMPT url=ws://");

    Serial.print(
        _endpoint.address
    );

    Serial.print(
        ":"
    );

    Serial.print(
        _endpoint.port
    );

    Serial.println(
        _endpoint.path
    );


    const int result =
        _webSocketClient->begin(
            _endpoint.path.c_str()
        );


    if (result != 0) {
        Serial.print(
            "ServerClient: WebSocket connection failed, result="
        );

        Serial.println(
            result
        );


        _webSocketClient->stop();


        _connected = false;

        _registered = false;

        if (_failedConnectionCycles < 255) ++_failedConnectionCycles;

        _reconnectIntervalMs = reconnectDelay(_failedConnectionCycles);

        Serial.print(
            "ServerClient: next reconnect in ms="
        );
        Serial.println(_reconnectIntervalMs);

        return;
    }


    _connected = true;
    ++_connectionGeneration;
    _pendingTemperatureControlState = TemperatureControlState{};
    _hasPendingTemperatureControlState = false;
    _latestTemperatureControlSequence = 0;
    _hasTemperatureControlSequence = false;

    _registered = false;

    _reconnectIntervalMs =
        INITIAL_RECONNECT_INTERVAL_MS;

    _connectedAtMs = millis();
    _lastRxMs = _connectedAtMs;
    _lastTxMs = _connectedAtMs;


    Serial.print('['); Serial.print(_connectedAtMs);
    Serial.println(" ms] WS_CONNECTED");


    sendRegistration();
}


void ServerClient::printDisconnectDiagnostics(const char* reason) const
{
    const unsigned long now = millis();
    const int wifiStatus = WiFi.status();
    Serial.print('['); Serial.print(now); Serial.println(" ms] WS_DISCONNECTED");
    Serial.print("  reason="); Serial.println(reason);
    Serial.print("  wifiStatus="); Serial.println(wifiStatus);
    Serial.print("  rssi="); Serial.println(wifiStatus == WL_CONNECTED ? WiFi.RSSI() : 0);
    Serial.print("  socketConnected=");
    Serial.println(_webSocketClient != nullptr && _webSocketClient->connected());
    Serial.print("  connectionAge="); Serial.println(now - _connectedAtMs);
    Serial.print("  lastRxAge="); Serial.println(now - _lastRxMs);
    Serial.print("  lastTxAge="); Serial.println(now - _lastTxMs);
}

void ServerClient::disconnect(const char* reason)
{
    if (_connected) {
        printDisconnectDiagnostics(reason);
    }


    _connected = false;

    _registered = false;
    _registrationEstablished = false;
    _pendingTemperatureRequest = "";
    _pendingMeasurementAssignment = "";
    _hasPendingMeasurementAssignment = false;
    _assignmentAcknowledgementRequired = false;
    _lastTemperatureRequest = "";
    _pendingTemperatureControlState = TemperatureControlState{};
    _hasPendingTemperatureControlState = false;
    _latestTemperatureControlSequence = 0;
    _hasTemperatureControlSequence = false;


    if (_webSocketClient != nullptr) {
        _webSocketClient->stop();
    }


    _wifiClient.stop();
}

void ServerClient::destroySocketClient()
{
    if (_webSocketClient != nullptr) {
        _webSocketClient->stop();
        delete _webSocketClient;
        _webSocketClient = nullptr;
    }
    _wifiClient.stop();
}


void ServerClient::sendRegistration()
{
    if (
        !_connected ||
        _webSocketClient == nullptr
    ) {
        return;
    }

    String message;

    message.reserve(240);

    message += "{\"type\":\"REGISTER_SENSOR\","
               "\"deviceId\":\"";
    message += _deviceIdentity.getDeviceId();
    message += "\",\"deviceName\":\"";
    message += _deviceIdentity.getDeviceName();
    message += "\",\"firmwareVersion\":\"";
    message += FIRMWARE_VERSION_STRING;
    message += "\"}";

    if (
        sendTextMessage(
            message,
            "registration"
        )
    ) {
        _registrationSentMs =
            millis();

        Serial.print(
            "ServerClient: registration sent: "
        );

        Serial.println(
            message
        );
    }
    else if (_failedConnectionCycles < 255) {
        ++_failedConnectionCycles;
    }
}


bool ServerClient::sendTextMessage(
    const String& message,
    const char* description,
    bool nonBlocking
)
{
    if (
        !_connected ||
        _webSocketClient == nullptr
    ) {
        return false;
    }

    if (
        message.length() >
            MAX_WEBSOCKET_MESSAGE_SIZE
    ) {
        Serial.print("ServerClient: ");
        Serial.print(description);
        Serial.println(" message exceeds WebSocket TX buffer.");

        disconnect("outgoing message exceeds TX buffer");
        return false;
    }

    const int beginResult =
        _webSocketClient->beginMessage(
            TYPE_TEXT
        );

    if (beginResult != 0) {
        Serial.print("ServerClient: failed to begin ");
        Serial.print(description);
        Serial.print(" message, result=");
        Serial.println(beginResult);

        disconnect("beginMessage failed");
        return false;
    }

    const size_t bytesWritten =
        _webSocketClient->write(
            reinterpret_cast<const uint8_t*>(
                message.c_str()
            ),
            message.length()
        );

    if (bytesWritten != message.length()) {
        Serial.print("ServerClient: incomplete ");
        Serial.print(description);
        Serial.print(" message write, bytes=");
        Serial.print(bytesWritten);
        Serial.print(" expected=");
        Serial.println(message.length());

        disconnect("incomplete WebSocket write");
        return false;
    }

    if (nonBlocking && !endMessageNonBlocking()) return false;
    const int endResult = nonBlocking ? 0 : _webSocketClient->endMessage();
    if (endResult != 0) {
        Serial.print("ServerClient: failed to end ");
        Serial.print(description);
        Serial.print(" message, result=");
        Serial.println(endResult);

        disconnect("endMessage failed");
        return false;
    }

    _lastTxMs = millis();
    Serial.print('['); Serial.print(_lastTxMs);
    Serial.print(" ms] WS_TX type="); Serial.print(description);
    Serial.print(" bytes="); Serial.println(message.length());
    return true;
}

bool ServerClient::endMessageNonBlocking()
{
    // Let ArduinoHttpClient add the WebSocket header and mask. Enqueue the
    // complete frame in one call without WiFiClient's socket write retries.
    uint8_t frame[MAX_WEBSOCKET_MESSAGE_SIZE + 14];
    _wifiClient.beginFrame(frame, sizeof(frame));
    const int result = _webSocketClient->endMessage();
    const size_t size = _wifiClient.endFrame();
    if (result != 0) {
        disconnect("could not assemble WebSocket frame");
        return false;
    }

    const int written = send(_wifiClient.fd(), frame, size, MSG_DONTWAIT);
    if (written == static_cast<int>(size)) return true;
    if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        Serial.println("ServerClient: socket could not accept temperature request frame.");
        return false;
    }
    // A partially written frame cannot be followed by regular socket traffic.
    disconnect("incomplete non-blocking WebSocket frame");
    return false;
}


void ServerClient::handleIncomingMessages()
{
    if (
        !_connected ||
        _webSocketClient == nullptr
    ) {
        return;
    }


    const int messageSize =
        _webSocketClient->parseMessage();


    if (messageSize <= 0) {
        return;
    }


    if (
        static_cast<size_t>(messageSize) >
            MAX_WEBSOCKET_MESSAGE_SIZE
    ) {
        Serial.print(
            "ServerClient: incoming message too large, bytes="
        );
        Serial.println(messageSize);

        disconnect("incoming message exceeds RX buffer");
        return;
    }


    const int messageType =
        _webSocketClient->messageType();


    _lastRxMs = millis();
    if (messageType == TYPE_PING) {
        Serial.print('['); Serial.print(_lastRxMs); Serial.println(" ms] WS_RX PING");
        return;
    }
    if (messageType == TYPE_PONG) {
        Serial.print('['); Serial.print(_lastRxMs); Serial.println(" ms] WS_RX PONG");
        return;
    }
    if (messageType != TYPE_TEXT) {
        Serial.print('['); Serial.print(_lastRxMs);
        Serial.print(" ms] WS_RX type="); Serial.println(messageType);
        return;
    }


    String message;

    message.reserve(
        messageSize
    );


    while (
        _webSocketClient->available()
    ) {
        const int value =
            _webSocketClient->read();


        if (value < 0) {
            break;
        }


        message +=
            static_cast<char>(
                value
            );
    }


    Serial.print('['); Serial.print(_lastRxMs);
    Serial.print(" ms] WS_RX TEXT bytes="); Serial.print(messageSize);
    Serial.print(" data=");

    Serial.println(
        message
    );


    handleMessage(
        message
    );
}


void ServerClient::handleMessage(const String& message)
{
    BoundedJson::Document document;
    if (!document.parse(message.c_str(), message.length(), MAX_WEBSOCKET_MESSAGE_SIZE) ||
        !document.root().isObject() || !document.root().member("type").isString()) {
        Serial.println("ServerClient: invalid JSON message.");
        return;
    }
    const auto root = document.root();
    const auto type = root.member("type");

    if (type.stringEquals("MEASUREMENT_ACK")) {
        uint32_t sequence;
        if (!root.member("sequence").unsignedInteger(sequence)) return;
        _measurementAcknowledgementSequence = sequence;
        _hasMeasurementAcknowledgement = true;
        return;
    }

    if (type.stringEquals("REGISTER_SENSOR_ACK")) {
        if (!_registered) {
            String finishedBeerId;
            const auto assignment = root.member("beerId");
            if (assignment.exists()) {
                char id[MAX_WEBSOCKET_MESSAGE_SIZE + 1];
                if (!assignment.copyString(id, sizeof(id)) || !isSafeFinishedBeerId(String(id))) {
                    Serial.println("ServerClient: invalid registration assignment.");
                    return;
                }
                finishedBeerId = id;
            }
            // Absence means unassigned in the existing gateway contract.
            queueMeasurementAssignment(finishedBeerId, false);
            _registered = true;
            _registrationEstablished = true;
            _failedConnectionCycles = 0;
            Serial.println("ServerClient: sensor registered.");
        }
        return;
    }

    if (type.stringEquals("STOP_MEASUREMENT")) {
        if (_pendingStopMeasurementRequests < 255) ++_pendingStopMeasurementRequests;
        return;
    }

    if (type.stringEquals("ASSIGN_MEASUREMENT")) {
        char id[MAX_WEBSOCKET_MESSAGE_SIZE + 1];
        if (!root.member("beerId").copyString(id, sizeof(id)) || !isSafeFinishedBeerId(String(id))) {
            Serial.println("ServerClient: invalid measurement assignment.");
            return;
        }
        queueMeasurementAssignment(String(id), true);
        return;
    }

    if (type.stringEquals("REQUEST_TEMPERATURE_MEASUREMENT")) {
        char id[37];
        if (!_registered || !root.member("requestId").copyString(id, sizeof(id))) return;
        const String requestId(id);
        if (!isCanonicalRequestId(requestId) || requestId == _lastTemperatureRequest) return;
        if (!_pendingTemperatureRequest.isEmpty()) {
            sendTemperatureRequestError(requestId, "SENSOR_BUSY");
        } else {
            _lastTemperatureRequest = requestId;
            _pendingTemperatureRequest = requestId;
        }
        return;
    }

    if (type.stringEquals("TEMPERATURE_CONTROL_STATE")) {
        TemperatureControlState state;
        if (!_registered || !root.member("controlEnabled").boolean(state.controlEnabled) ||
            !root.member("sequence").unsignedInteger(state.sequence)) return;
        const auto target = root.member("targetTemperature");
        if (!target.exists()) return;
        if (!target.isNull()) {
            double temperature;
            if (!target.number(temperature)) return;
            state.targetTemperatureC = static_cast<float>(temperature);
            if (!std::isfinite(state.targetTemperatureC)) return;
            state.targetTemperatureValid = true;
        }
        // Only a new per-connection sequence may refresh the reception time.
        if (_hasTemperatureControlSequence && state.sequence <= _latestTemperatureControlSequence) return;
        _latestTemperatureControlSequence = state.sequence;
        _hasTemperatureControlSequence = true;
        state.receivedAtMs = millis();
        state.connectionGeneration = _connectionGeneration;
        _pendingTemperatureControlState = state;
        _hasPendingTemperatureControlState = true;
        return;
    }

    Serial.println("ServerClient: unknown message type.");
}

bool ServerClient::isSafeFinishedBeerId(const String& value)
{
    if (value.isEmpty()) return false;
    for (size_t i = 0; i < value.length(); ++i) {
        const char c = value[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
    }
    return true;
}

bool ServerClient::sendMeasurement(
    const OutboxEntry& measurement,
    uint32_t nowMs,
    const String& requestId
)
{
    if (!_connected || !_registered || _webSocketClient == nullptr ||
        _hasPendingMeasurementAssignment) {
        return false;
    }

    String message;
    message.reserve(220);
    if (measurement.type == MeasurementType::TEMPERATURE) {
        message += "{\"type\":\"TEMPERATURE_MEASUREMENT\",\"deviceId\":\"";
        message += _deviceIdentity.getDeviceId();
        message += "\",\"sequence\":";
        message += String(measurement.sequence);
        message += ",\"beerTemperature\":";
        if (measurement.payload.temperature.beerTemperatureValid) {
            message += String(measurement.payload.temperature.beerTemperature, 1);
        } else {
            message += "null";
        }
        message += ",\"ambientTemperature\":";
        if (measurement.payload.temperature.ambientTemperatureValid) {
            message += String(measurement.payload.temperature.ambientTemperature, 1);
        } else {
            message += "null";
        }
        // Pressure expires independently of the queued temperature snapshot.
        // Omission is already part of the existing optional-field contract.
        if (measurement.payload.temperature.pressureAvailable &&
            nowMs - measurement.capturedAtMs <=
                measurement.payload.temperature.pressureValidForMs) {
            message += ",\"pressurePa\":";
            message += String(measurement.payload.temperature.pressurePa, 2);
        }
        message += ",\"measurementAgeSeconds\":";
        message += String(measurement.ageSeconds(nowMs));
        if (!requestId.isEmpty()) {
            message += ",\"requestId\":\"";
            message += requestId;
            message += "\"";
        }
    } else {
        message += "{\"type\":\"BUBBLE_ACTIVITY\",\"deviceId\":\"";
        message += _deviceIdentity.getDeviceId();
        message += "\",\"sequence\":";
        message += String(measurement.sequence);
        message += ",\"bubbleCount\":";
        message += String(measurement.payload.bubbleActivity.bubbleCount);
        message += ",\"windowSeconds\":";
        message += String(measurement.payload.bubbleActivity.windowSeconds);
        message += ",\"averagePressureDeltaPa\":";
        message += String(
            measurement.payload.bubbleActivity.averagePressureDeltaPa,
            2
        );
        message += ",\"windowEndAgeSeconds\":";
        message += String(measurement.ageSeconds(nowMs));
    }
    message += "}";
    return sendTextMessage(message, "measurement", !requestId.isEmpty());
}

bool ServerClient::sendMeasurementState(MeasurementState state)
{
    if (!_connected || !_registered || _webSocketClient == nullptr) {
        return false;
    }

    const char* stateName = nullptr;
    switch (state) {
        case MeasurementState::IDLE:
            stateName = "IDLE";
            break;
        case MeasurementState::RUNNING:
            stateName = "RUNNING";
            break;
        case MeasurementState::PAUSED:
            stateName = "PAUSED";
            break;
    }

    String message;
    message.reserve(120);
    message += "{\"type\":\"MEASUREMENT_STATE_CHANGED\",\"deviceId\":\"";
    message += _deviceIdentity.getDeviceId();
    message += "\",\"state\":\"";
    message += stateName;
    message += "\"}";
    return sendTextMessage(message, "measurement runtime state");
}

bool ServerClient::takeMeasurementAcknowledgement(uint32_t& sequence)
{
    if (!_hasMeasurementAcknowledgement) return false;
    sequence = _measurementAcknowledgementSequence;
    _hasMeasurementAcknowledgement = false;
    return true;
}

bool ServerClient::takeTemperatureControlState(TemperatureControlState& state)
{
    if (!_hasPendingTemperatureControlState) return false;
    if (!_connected || !_registered ||
        _pendingTemperatureControlState.connectionGeneration != _connectionGeneration) {
        _hasPendingTemperatureControlState = false;
        return false;
    }
    state = _pendingTemperatureControlState;
    _hasPendingTemperatureControlState = false;
    return true;
}

void ServerClient::clearTemperatureControlState()
{
    _pendingTemperatureControlState = TemperatureControlState{};
    _hasPendingTemperatureControlState = false;
}
