#include "network/Log.h"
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
        LOG(ERROR, "WebSocket", "ServerClient: no valid server configuration.");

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


    LOG(DEBUG, "WebSocket", "WS_CONFIGURED host=%s port=%u", _endpoint.address.c_str(), static_cast<unsigned>(_endpoint.port));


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
        LOG(DEBUG, "WebSocket", "WS_RECONNECT_SCHEDULED delay=%lu", _reconnectIntervalMs);

        return;
    }


    handleIncomingMessages();


    if (
        _connected &&
        !_registered &&
        millis() - _registrationSentMs >=
            REGISTRATION_TIMEOUT_MS
    ) {
        LOG(WARN, "WebSocket", "ServerClient: registration ACK timed out.");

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

void ServerClient::queueMeasurementAssignment(const String& beerId, bool acknowledgementRequired, const String& assignmentId)
{
    _pendingMeasurementAssignment = beerId;
    _pendingAssignmentId = assignmentId;
    _assignmentAcknowledgementRequired = acknowledgementRequired;
    _hasPendingMeasurementAssignment = true;
}

bool ServerClient::takeMeasurementAssignment(String& beerId, bool& acknowledgementRequired, String* assignmentId)
{
    if (!_hasPendingMeasurementAssignment) return false;
    beerId = _pendingMeasurementAssignment;
    if (assignmentId) *assignmentId = _pendingAssignmentId;
    acknowledgementRequired = _assignmentAcknowledgementRequired;
    _pendingMeasurementAssignment = "";
    _hasPendingMeasurementAssignment = false;
    return true;
}

bool ServerClient::assignFinishedBeerContext(const String& beerId, const String& assignmentId)
{
    if (!isSafeFinishedBeerId(beerId)) return false;
    if (!assignmentId.isEmpty() && !isSafeAssignmentId(assignmentId)) return false;
    _finishedBeerId = beerId;
    _assignmentId = assignmentId;
    return true;
}

bool ServerClient::sendAssignMeasurementAck(const String& beerId, const String& assignmentId)
{
    if (!isSafeFinishedBeerId(beerId)) return false;
    String message = String("{\"type\":\"ASSIGN_MEASUREMENT_ACK\",\"beerId\":\"") + beerId + "\"";
    if (_measurementProtocolV2 && !assignmentId.isEmpty()) message += String(",\"assignmentId\":\"") + assignmentId + "\"";
    message += "}";
    return sendTextMessage(
        message,
        "measurement assignment ACK"
    );
}

bool ServerClient::takeTemperatureRequest(String& requestId, String* assignmentId)
{
    if (_pendingTemperatureRequest.isEmpty()) return false;
    requestId = _pendingTemperatureRequest;
    if (assignmentId) *assignmentId = _pendingTemperatureRequestAssignmentId;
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
    _assignmentId = "";
    _hasMeasurementAcknowledgement = false;
    _hasMeasurementRejection = false;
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

    LOG(DEBUG, "WebSocket", "ServerClient: WiFi connection lost.");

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
    LOG(DEBUG, "WebSocket", "WS_RECONNECT_SCHEDULED delay=0");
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
        LOG(DEBUG, "WebSocket", "ServerClient: recreating WebSocket and TCP clients.");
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
            LOG(ERROR, "WebSocket", "ServerClient: failed to allocate WebSocket client.");

            _connected = false;
            _registered = false;

            return;
        }
    }
    else {
        _webSocketClient->stop();
    }


    _wifiClient.stop();


    LOG(DEBUG, "WebSocket", "WS_CONNECT_ATTEMPT host=%s port=%u", _endpoint.address.c_str(), static_cast<unsigned>(_endpoint.port));


    const int result =
        _webSocketClient->begin(
            _endpoint.path.c_str()
        );


    if (result != 0) {
        if (_failedConnectionCycles == 0) {
            LOG(ERROR, "WebSocket", "WS_CONNECT_FAILED result=%d", result);
        } else {
            LOG(DEBUG, "WebSocket", "WS_CONNECT_FAILED result=%d", result);
        }


        _webSocketClient->stop();


        _connected = false;

        _registered = false;

        if (_failedConnectionCycles < 255) ++_failedConnectionCycles;

        _reconnectIntervalMs = reconnectDelay(_failedConnectionCycles);

        LOG(DEBUG, "WebSocket", "WS_RECONNECT_SCHEDULED delay=%lu", _reconnectIntervalMs);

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


    LOG(INFO, "WebSocket", "WS_CONNECTED");


    sendRegistration();
}


void ServerClient::printDisconnectDiagnostics(const char* reason) const
{
    const unsigned long now = millis();
    const int wifiStatus = WiFi.status();
    LOG(WARN, "WebSocket",
        "WS_DISCONNECTED reason=%s wifiStatus=%d rssi=%ld socketConnected=%d connectionAge=%lu lastRxAge=%lu lastTxAge=%lu",
        reason, wifiStatus, wifiStatus == WL_CONNECTED ? static_cast<long>(WiFi.RSSI()) : 0L,
        _webSocketClient != nullptr && _webSocketClient->connected(),
        now - _connectedAtMs, now - _lastRxMs, now - _lastTxMs);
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
    _pendingTemperatureRequestAssignmentId = "";
    _hasMeasurementAcknowledgement = false;
    _hasMeasurementRejection = false;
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
        LOG(ERROR, "WebSocket", "WS_TX_OVERSIZE type=%s", description);

        disconnect("outgoing message exceeds TX buffer");
        return false;
    }

    const int beginResult =
        _webSocketClient->beginMessage(
            TYPE_TEXT
        );

    if (beginResult != 0) {
        LOG(ERROR, "WebSocket", "WS_TX_BEGIN_FAILED type=%s result=%d", description, beginResult);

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
        LOG(ERROR, "WebSocket", "WS_TX_INCOMPLETE type=%s bytes=%u expected=%u", description, static_cast<unsigned>(bytesWritten), static_cast<unsigned>(message.length()));

        disconnect("incomplete WebSocket write");
        return false;
    }

    if (nonBlocking && !endMessageNonBlocking()) return false;
    const int endResult = nonBlocking ? 0 : _webSocketClient->endMessage();
    if (endResult != 0) {
        LOG(ERROR, "WebSocket", "WS_TX_END_FAILED type=%s result=%d", description, endResult);

        disconnect("endMessage failed");
        return false;
    }

    _lastTxMs = millis();
    LOG(DEBUG, "WebSocket", "WS_TX type=%s bytes=%u data=%s",
        description, static_cast<unsigned>(message.length()), message.c_str());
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
        LOG(DEBUG, "WebSocket", "ServerClient: socket could not accept temperature request frame.");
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
        LOG(WARN, "WebSocket", "WS_RX_OVERSIZE bytes=%d", messageSize);

        disconnect("incoming message exceeds RX buffer");
        return;
    }


    const int messageType =
        _webSocketClient->messageType();


    _lastRxMs = millis();
    if (messageType == TYPE_PING) {
        LOG(DEBUG, "WebSocket", "WS_RX PING");
        return;
    }
    if (messageType == TYPE_PONG) {
        LOG(DEBUG, "WebSocket", "WS_RX PONG");
        return;
    }
    if (messageType != TYPE_TEXT) {
        LOG(DEBUG, "WebSocket", "WS_RX type=%d", messageType);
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


    handleMessage(
        message
    );
}


void ServerClient::handleMessage(const String& message)
{
    BoundedJson::Document document;
    if (!document.parse(message.c_str(), message.length(), MAX_WEBSOCKET_MESSAGE_SIZE) ||
        !document.root().isObject() || !document.root().member("type").isString()) {
        logInvalidMessage("invalid_json");
        return;
    }
    const auto root = document.root();
    const auto type = root.member("type");
    if (Log::enabled(LogLevel::DEBUG)) {
        // Only print complete inbound payloads using known, scalar protocol fields.
        // Unknown fields and nested data can carry credentials or other private data.
        bool knownType = false;
        for (const char* name : {"MEASUREMENT_ACK", "REGISTER_SENSOR_ACK", "STOP_MEASUREMENT",
                                 "ASSIGN_MEASUREMENT", "REQUEST_TEMPERATURE_MEASUREMENT", "TEMPERATURE_CONTROL_STATE"}) {
            if (type.stringEquals(name)) {
                knownType = true;
                break;
            }
        }
        size_t knownTokens = 1;
        for (const char* key : {"type", "sequence", "beerId", "requestId", "controlEnabled", "targetTemperature"}) {
            const auto value = root.member(key);
            if (value.exists() && !value.isObject() && !value.isArray()) knownTokens += 2;
        }
        LOG(DEBUG, "WebSocket", "WS_RX TEXT bytes=%u data=%s", static_cast<unsigned>(message.length()),
            knownType && document.tokenCount() == knownTokens ? message.c_str() : "[omitted: unrecognized type or fields]");
    }

    if (type.stringEquals("MEASUREMENT_ACK")) {
        uint32_t sequence;
        if (!_registered || !root.member("sequence").unsignedInteger(sequence)) return;
        char assignment[20] = {};
        if (root.member("assignmentId").exists() &&
            (!root.member("assignmentId").copyString(assignment, sizeof(assignment)) || !isSafeAssignmentId(String(assignment)))) return;
        _measurementAcknowledgementSequence = sequence;
        _measurementAcknowledgementAssignmentId = assignment;
        _hasMeasurementAcknowledgement = true;
        return;
    }

    if (type.stringEquals("MEASUREMENT_REJECTED")) {
        uint32_t sequence;
        bool retryable = true;
        char assignment[20] = {}, code[49] = {};
        if (!_registered || !_measurementProtocolV2 ||
            !root.member("sequence").unsignedInteger(sequence) ||
            !root.member("retryable").boolean(retryable) || retryable ||
            !root.member("code").copyString(code, sizeof(code)) || !isSafeFinishedBeerId(String(code))) return;
        if (root.member("assignmentId").exists() &&
            (!root.member("assignmentId").copyString(assignment, sizeof(assignment)) || !isSafeAssignmentId(String(assignment)))) return;
        _measurementRejectionSequence = sequence;
        _measurementRejectionAssignmentId = assignment;
        _measurementRejectionCode = code;
        _hasMeasurementRejection = true;
        return;
    }

    if (type.stringEquals("REGISTER_SENSOR_ACK")) {
        if (!_registered) {
            String finishedBeerId;
            char revision[20] = {};
            uint32_t protocol = 0;
            if (root.member("measurementProtocol").exists() &&
                !root.member("measurementProtocol").unsignedInteger(protocol)) return;
            const bool version2 = protocol == 2;
            const auto assignment = root.member("beerId");
            if (assignment.exists()) {
                char id[MAX_WEBSOCKET_MESSAGE_SIZE + 1];
                if (!assignment.copyString(id, sizeof(id)) || !isSafeFinishedBeerId(String(id))) {
                    logInvalidMessage("invalid_registration_assignment");
                    return;
                }
                finishedBeerId = id;
            }
            if (version2 && !finishedBeerId.isEmpty() &&
                (!root.member("assignmentId").copyString(revision, sizeof(revision)) || !isSafeAssignmentId(String(revision)))) {
                logInvalidMessage("missing_registration_assignment_revision");
                return;
            }
            _measurementProtocolV2 = version2;
            // Absence means unassigned in the existing gateway contract.
            queueMeasurementAssignment(finishedBeerId, false, String(revision));
            _registered = true;
            _registrationEstablished = true;
            _failedConnectionCycles = 0;
            LOG(INFO, "WebSocket", "ServerClient: sensor registered.");
        }
        return;
    }

    if (type.stringEquals("STOP_MEASUREMENT")) {
        if (_pendingStopMeasurementRequests < 255) ++_pendingStopMeasurementRequests;
        return;
    }

    if (type.stringEquals("ASSIGN_MEASUREMENT")) {
        char id[MAX_WEBSOCKET_MESSAGE_SIZE + 1];
        char revision[20] = {};
        if (!root.member("beerId").copyString(id, sizeof(id)) || !isSafeFinishedBeerId(String(id))) {
            logInvalidMessage("invalid_measurement_assignment");
            return;
        }
        if (_measurementProtocolV2 &&
            (!root.member("assignmentId").copyString(revision, sizeof(revision)) || !isSafeAssignmentId(String(revision)))) {
            logInvalidMessage("missing_assignment_revision"); return;
        }
        queueMeasurementAssignment(String(id), true, String(revision));
        return;
    }

    if (type.stringEquals("REQUEST_TEMPERATURE_MEASUREMENT")) {
        char id[37];
        if (!_registered || !root.member("requestId").copyString(id, sizeof(id))) return;
        const String requestId(id);
        if (!isCanonicalRequestId(requestId) || requestId == _lastTemperatureRequest) return;
        char revision[20] = {};
        if (_measurementProtocolV2 &&
            (!root.member("assignmentId").copyString(revision, sizeof(revision)) ||
             !isSafeAssignmentId(String(revision)) || String(revision) != _assignmentId)) {
            sendTemperatureRequestError(requestId, "STALE_ASSIGNMENT"); return;
        }
        if (!_pendingTemperatureRequest.isEmpty()) {
            sendTemperatureRequestError(requestId, "SENSOR_BUSY");
        } else {
            _lastTemperatureRequest = requestId;
            _pendingTemperatureRequest = requestId;
            _pendingTemperatureRequestAssignmentId = revision;
        }
        return;
    }

    if (type.stringEquals("TEMPERATURE_CONTROL_STATE")) {
        TemperatureControlState state;
        if (!_registered || !root.member("controlEnabled").boolean(state.controlEnabled) ||
            !root.member("sequence").unsignedInteger(state.sequence)) return;
        const auto target = root.member("targetTemperature");
        if (!target.exists()) {
            logInvalidMessage("missing_target_temperature_field");
            return;
        }
        if (!target.isNull()) {
            double temperature;
            if (!target.number(temperature)) {
                logInvalidMessage("invalid_target_temperature");
                return;
            }
            state.targetTemperatureC = static_cast<float>(temperature);
            if (!std::isfinite(state.targetTemperatureC)) {
                logInvalidMessage("invalid_target_temperature");
                return;
            }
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

    LOG(DEBUG, "WebSocket", "ServerClient: unknown message type.");
}

void ServerClient::logInvalidMessage(const char* reason)
{
    const unsigned long now = millis();
    if (_invalidMessageLogged && now - _lastInvalidMessageMs < 30000) return;
    _invalidMessageLogged = true;
    _lastInvalidMessageMs = now;
    LOG(WARN, "WebSocket", "WS_RX_INVALID reason=%s", reason);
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

bool ServerClient::isSafeAssignmentId(const String& value)
{
    if (value.isEmpty() || value.length() > 19 || value[0] == '0') return false;
    for (size_t i = 0; i < value.length(); ++i) if (value[i] < '0' || value[i] > '9') return false;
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
        // A sequence identifies immutable capture-time content, including pressure.
        if (measurement.payload.temperature.pressureAvailable) {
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
    if (_measurementProtocolV2) {
        if (measurement.assignmentId[0]) {
            message += ",\"assignmentId\":\"";
            message += measurement.assignmentId;
            message += "\"";
        }
        if (measurement.startsNewSegment) message += ",\"startsNewSegment\":true";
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

bool ServerClient::takeMeasurementAcknowledgement(uint32_t& sequence, String* assignmentId)
{
    if (!_hasMeasurementAcknowledgement) return false;
    sequence = _measurementAcknowledgementSequence;
    if (assignmentId) *assignmentId = _measurementAcknowledgementAssignmentId;
    _hasMeasurementAcknowledgement = false;
    return true;
}

bool ServerClient::takeMeasurementRejection(uint32_t& sequence, String& assignmentId, String& code)
{
    if (!_hasMeasurementRejection) return false;
    _hasMeasurementRejection = false;
    sequence = _measurementRejectionSequence;
    assignmentId = _measurementRejectionAssignmentId;
    code = _measurementRejectionCode;
    return true;
}

void ServerClient::recordMeasurementRejection(uint32_t sequence, const String& code)
{
    if (_rejectedMeasurementCount != UINT32_MAX) ++_rejectedMeasurementCount;
    _lastRejectedSequence = sequence;
    _lastRejectionCode = code;
    LOG(ERROR, "MeasurementTransport", "MEASUREMENT_REJECTED sequence=%lu code=%s count=%lu",
        static_cast<unsigned long>(sequence), code.c_str(), static_cast<unsigned long>(_rejectedMeasurementCount));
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
