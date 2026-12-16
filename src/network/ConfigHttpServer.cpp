#include "network/Log.h"
#include "network/ConfigHttpServer.h"
#include "network/BoundedJson.h"
#include "config/Config.h"
#include "config/BuildInfo.h"
#include "ConfigPage.h"
#include "network/ServerClient.h"
#include "sensors/PressureSensor.h"
#include "sensors/TemperatureSensor.h"

#include <cmath>
#include <cstdlib>

namespace {
String jsonEscape(const String& input);
constexpr uint16_t PORT = 80;
constexpr size_t MAX_HEADERS = 1024, MAX_BODY = 2048, BYTE_BUDGET = 256;

bool readLogLevel(BoundedJson::Value value, LogLevel& level)
{
    char name[6];
    return value.copyString(name, sizeof(name)) && parseLogLevel(name, level);
}

// Keep the parsing buffers out of the request handler's stack frame so
// they are released before the NVS write or HTTP response.
[[gnu::noinline]] bool parseLogLevelRequest(const String& json, LogLevel& level)
{
    BoundedJson::Document document;
    return document.parse(json.c_str(), json.length(), MAX_BODY) &&
        document.root().isObject() && document.tokenCount() == 3 &&
        readLogLevel(document.root().member("level"), level);
}

[[gnu::noinline]] bool parseConfig(const String& json, SensorConfig& config, String& error)
{
    BoundedJson::Document document;
#define BAD(msg) do { error = msg; return false; } while (0)
    if (!document.parse(json.c_str(), json.length(), MAX_BODY) || !document.root().isObject())
        BAD("invalid JSON configuration");
    static const char* forbidden[] = {"deviceId","deviceName","ssid","password","sequence","flashAddress","outboxCapacity","ackTimeout"};
    for (const char* key : forbidden) {
        if (document.containsKey(key)) { error = String("protected field: ") + key; return false; }
    }
    const auto root = document.root();
    const auto diagnostics = root.member("diagnostics");
    const auto pressure = root.member("pressure");
    const auto aggregation = root.member("aggregation");
    const auto temperature = root.member("temperature");
    if (!diagnostics.isObject() || !pressure.isObject() || !aggregation.isObject() || !temperature.isObject())
        BAD("configuration sections must be objects");
    uint32_t version;
    if (!root.member("version").unsignedInteger(version) || version != 1) BAD("version must be 1");

    // No caller state changes until all required fields and domain checks pass.
    SensorConfig candidate = config;
    if (!diagnostics.member("events").boolean(candidate.eventDiagnosticsEnabled) ||
        !diagnostics.member("rawPressure").boolean(candidate.rawPressureDiagnosticsEnabled))
        BAD("diagnostics values must be JSON booleans");
    if (!root.member("remoteLoggingEnabled").boolean(candidate.remoteLoggingEnabled))
        BAD("remoteLoggingEnabled must be a JSON boolean");
    const auto level = root.member("logLevel");
    const auto legacyExtended = root.member("extendedRemoteLogging");
    if (level.exists()) {
        if (!readLogLevel(level, candidate.logLevel)) BAD("logLevel must be DEBUG, INFO, WARN or ERROR");
    } else if (legacyExtended.exists()) {
        bool extended;
        if (!legacyExtended.boolean(extended)) BAD("extendedRemoteLogging must be a JSON boolean");
        candidate.logLevel = extended ? LogLevel::DEBUG : LogLevel::INFO;
    }
    if (!root.member("remoteLoggingUrl").copyString(candidate.remoteLoggingUrl, sizeof(candidate.remoteLoggingUrl)))
        BAD("remoteLoggingUrl missing, invalid, or too long");
    if (!pressure.member("sampleIntervalMs").unsignedInteger(candidate.sampleIntervalMs) ||
        !pressure.member("calibrationMs").unsignedInteger(candidate.calibrationMs) ||
        !pressure.member("minDurationMs").unsignedInteger(candidate.minDurationMs) ||
        !pressure.member("maxDurationMs").unsignedInteger(candidate.maxDurationMs) ||
        !pressure.member("refractoryMs").unsignedInteger(candidate.refractoryMs) ||
        !aggregation.member("windowMs").unsignedInteger(candidate.bubbleActivityWindowMs))
        BAD("integer field missing or invalid");
    double number;
#define FLOAT_FIELD(object, key, field) if (!(object).member(key).number(number)) BAD(key " missing or invalid"); else candidate.field = static_cast<float>(number)
    FLOAT_FIELD(pressure, "minTriggerDeltaPa", minTriggerDeltaPa);
    FLOAT_FIELD(pressure, "noiseFactor", noiseFactor);
    FLOAT_FIELD(pressure, "releaseFactor", releaseFactor);
    FLOAT_FIELD(pressure, "baselineTrackingAlpha", baselineTrackingAlpha);
    FLOAT_FIELD(temperature, "sendDeltaC", temperatureSendDeltaC);
    FLOAT_FIELD(temperature, "temperatureHysteresisC", temperatureHysteresisC);
#undef FLOAT_FIELD
    if (!temperature.member("minimumHeatingOnTimeSeconds").unsignedInteger(candidate.minimumHeatingOnTimeSeconds) ||
        !temperature.member("minimumHeatingOffTimeSeconds").unsignedInteger(candidate.minimumHeatingOffTimeSeconds) ||
        !temperature.member("temperatureMeasurementMaxAgeMs").unsignedInteger(candidate.temperatureMeasurementMaxAgeMs) ||
        !temperature.member("temperatureControlStateMaxAgeMs").unsignedInteger(candidate.temperatureControlStateMaxAgeMs))
        BAD("temperature control integer field missing or invalid");
    const auto sampleInterval = temperature.member("sampleIntervalSeconds");
    const auto supportInterval = temperature.member("supportIntervalMinutes");
    if (sampleInterval.exists() && !sampleInterval.unsignedInteger(candidate.temperatureSampleIntervalSeconds))
        BAD("temperature sampleIntervalSeconds must be an unsigned integer");
    if (supportInterval.exists() && !supportInterval.unsignedInteger(candidate.temperatureSupportIntervalMinutes))
        BAD("temperature supportIntervalMinutes must be an unsigned integer");
    const char* validation = nullptr;
    if (!candidate.validate(validation)) BAD(validation);
    config = candidate;
    return true;
#undef BAD
}

[[gnu::noinline]] bool parseDeviceName(const String& json, String& name)
{
    BoundedJson::Document document;
    if (!document.parse(json.c_str(), json.length(), MAX_BODY) || !document.root().isObject()) return false;
    // Preserve updateDeviceName's existing trim-before-length-check behaviour.
    // The full decoded text can never exceed the already bounded request body.
    char decoded[MAX_BODY + 1];
    if (!document.root().member("name").copyString(decoded, sizeof(decoded))) return false;
    name = decoded;
    return true;
}

String configJson(const SensorConfig& c)
{
    String s = "{\"version\":1,\"diagnostics\":{\"events\":"; s += c.eventDiagnosticsEnabled ? "true" : "false";
    s += ",\"rawPressure\":"; s += c.rawPressureDiagnosticsEnabled ? "true" : "false";
    s += "},\"pressure\":{\"sampleIntervalMs\":" + String(c.sampleIntervalMs) + ",\"calibrationMs\":" + String(c.calibrationMs);
    s += ",\"minTriggerDeltaPa\":" + String(c.minTriggerDeltaPa,6) + ",\"noiseFactor\":" + String(c.noiseFactor,6) + ",\"releaseFactor\":" + String(c.releaseFactor,6);
    s += ",\"minDurationMs\":" + String(c.minDurationMs) + ",\"maxDurationMs\":" + String(c.maxDurationMs) + ",\"refractoryMs\":" + String(c.refractoryMs);
    s += ",\"baselineTrackingAlpha\":" + String(c.baselineTrackingAlpha,6) + "},\"aggregation\":{\"windowMs\":" + String(c.bubbleActivityWindowMs);
    s += "},\"temperature\":{\"sendDeltaC\":" + String(c.temperatureSendDeltaC,6);
    s += ",\"sampleIntervalSeconds\":" + String(c.temperatureSampleIntervalSeconds);
    s += ",\"supportIntervalMinutes\":" + String(c.temperatureSupportIntervalMinutes);
    s += ",\"temperatureHysteresisC\":" + String(c.temperatureHysteresisC,6);
    s += ",\"minimumHeatingOnTimeSeconds\":" + String(c.minimumHeatingOnTimeSeconds);
    s += ",\"minimumHeatingOffTimeSeconds\":" + String(c.minimumHeatingOffTimeSeconds);
    s += ",\"temperatureMeasurementMaxAgeMs\":" + String(c.temperatureMeasurementMaxAgeMs);
    s += ",\"temperatureControlStateMaxAgeMs\":" + String(c.temperatureControlStateMaxAgeMs);
    s += "},\"remoteLogging\":{\"enabled\":";
    s += c.remoteLoggingEnabled ? "true" : "false";
    s += ",\"url\":\"" + jsonEscape(c.remoteLoggingUrl) + "\"";
    s += ",\"extended\":";
    s += c.logLevel == LogLevel::DEBUG ? "true" : "false";
    s += ",\"level\":\"";
    s += logLevelName(c.logLevel);
    s += "\"}";
    s += "}";
    return s;
}

const char* measurementStateName(MeasurementState state)
{
    switch (state) {
        case MeasurementState::IDLE: return "IDLE";
        case MeasurementState::RUNNING: return "RUNNING";
        case MeasurementState::PAUSED: return "PAUSED";
    }
    return "UNKNOWN";
}

String sensorIdString(const TemperatureSensorId& id)
{
    if (!id.isPresent()) return "";
    static const char HEX_DIGITS[] = "0123456789ABCDEF";
    String value;
    value.reserve(23);
    for (size_t i = 0; i < TemperatureSensorId::SIZE; ++i) {
        if (i > 0) value += ':';
        value += HEX_DIGITS[(id.bytes[i] >> 4) & 0x0F];
        value += HEX_DIGITS[id.bytes[i] & 0x0F];
    }
    return value;
}

TemperatureSensorId sensorIdFromAddress(const DeviceAddress& address)
{
    TemperatureSensorId id;
    for (size_t i = 0; i < TemperatureSensorId::SIZE; ++i) id.bytes[i] = address[i];
    return id;
}

void appendError(String& json, bool& first, const String& error)
{
    if (!first) json += ',';
    json += '\"'; json += jsonEscape(error); json += '\"';
    first = false;
}

// Only cached driver state is serialized here: HTTP must never touch OneWire.
const char* connectionStateName(SensorConnectionState state)
{
    switch (state) {
        case SensorConnectionState::NOT_CONFIGURED: return "NOT_CONFIGURED";
        case SensorConnectionState::CONNECTED: return "CONNECTED";
        case SensorConnectionState::DISCONNECTED: return "DISCONNECTED";
        case SensorConnectionState::UNKNOWN: return "UNKNOWN";
    }
    return "UNKNOWN";
}

const char* temperatureMeasurementStateName(TemperatureMeasurementState state)
{
    switch (state) {
        case TemperatureMeasurementState::VALID: return "VALID";
        case TemperatureMeasurementState::CONVERSION_ERROR: return "CONVERSION_ERROR";
        case TemperatureMeasurementState::READ_ERROR: return "READ_ERROR";
        case TemperatureMeasurementState::CRC_ERROR: return "CRC_ERROR";
        case TemperatureMeasurementState::INVALID_VALUE: return "INVALID_VALUE";
        case TemperatureMeasurementState::STALE: return "STALE";
        case TemperatureMeasurementState::UNKNOWN: return "UNKNOWN";
    }
    return "UNKNOWN";
}

void appendOptionalMs(String& json, bool known, uint32_t value)
{
    if (known) json += String(value);
    else json += "null";
}

void appendTemperatureHealth(String& json, const TemperatureSensorSnapshot& state, uint32_t now)
{
    const bool connected = state.connection == SensorConnectionState::CONNECTED;
    const bool confirmed = state.hasCurrentReachabilityConfirmation();
    const bool cached = state.hasConfirmedReachability && state.connection != SensorConnectionState::DISCONNECTED;
    json += "{\"configured\":"; json += state.configured ? "true" : "false";
    json += ",\"present\":"; json += connected ? "true" : "false";
    json += ",\"connectionState\":\""; json += connectionStateName(state.connection);
    json += "\",\"reachabilityEvidence\":\""; json += confirmed ? "CONFIRMED" : cached ? "CACHED" : "NONE";
    json += "\",\"measurementState\":\""; json += temperatureMeasurementStateName(state.measurement);
    json += "\",\"currentC\":";
    if (state.hasCurrentMeasurement()) json += String(state.currentTemperature(), 2); else json += "null";
    json += ",\"lastValidC\":";
    if (state.lastValid.valid) json += String(state.lastValid.celsius, 2); else json += "null";
    json += ",\"measurementAgeMs\":"; appendOptionalMs(json, state.lastValid.valid, now - state.lastValid.atMs);
    json += ",\"assignmentError\":\""; json += jsonEscape(state.assignmentError ? state.assignmentError : "");
    json += "\",\"lastError\":\""; json += jsonEscape(state.lastError ? state.lastError : "");
    json += "\",\"lastAttemptMs\":"; appendOptionalMs(json, state.hasAttempted, state.lastAttemptMs);
    json += ",\"lastSuccessMs\":"; appendOptionalMs(json, state.lastValid.valid, state.lastValid.atMs);
    json += ",\"lastReachabilityCheckMs\":"; appendOptionalMs(json, state.hasReachabilityCheck, state.lastReachabilityCheckMs);
    json += ",\"lastConfirmedReachabilityMs\":"; appendOptionalMs(json, state.hasConfirmedReachability, state.lastConfirmedReachabilityMs);
    json += ",\"consecutiveReachabilityFailures\":"; json += String(state.consecutiveReachabilityFailures);
    json += ",\"totalReachabilityFailures\":"; json += String(state.totalReachabilityFailures);
    json += ",\"consecutiveFailures\":"; json += String(state.consecutiveFailures);
    json += ",\"historicalLastError\":\""; json += jsonEscape(state.historicalLastError ? state.historicalLastError : "");
    json += "\",\"lastFailureMs\":"; json += String(state.lastFailureMs);
    json += ",\"totalFailures\":"; json += String(state.totalFailures);
    json += '}';
}

String statusJson(const MeasurementSession& session, const ServerClient& gateway,
    const TemperatureSensor& temperature, const PressureSensor& pressure)
{
    const auto ambient = temperature.getAmbientSnapshot();
    const auto beer = temperature.getBeerSnapshot();
    const uint32_t now = millis();
    const bool temperatureAttempted = temperature.hasMeasurementAttempted();
    const bool temperatureReady = temperature.isLastMeasurementValid();
    const bool pressureAvailable = pressure.isAvailable();
    const bool pressureAttempted = pressure.hasReadAttempted();
    const bool pressureReadValid = pressure.isLastReadValid();
    const bool pressureReady = pressure.hasFreshMeasurement(millis());

    String s = "{\"measurementState\":\"";
    s += measurementStateName(session.getState());
    s += "\",\"firmwareVersion\":\"";
    s += jsonEscape(FIRMWARE_VERSION_STRING);
    s += "\",\"build\":{\"commit\":\""; s += BUILD_GIT_COMMIT;
    s += "\",\"dirty\":\""; s += BUILD_GIT_DIRTY;
    s += "\",\"arduino\":\""; s += BUILD_ARDUINO_VERSION;
    s += "\",\"idf\":\""; s += BUILD_IDF_VERSION;
    s += "\",\"framework\":\""; s += jsonEscape(BUILD_FRAMEWORK_PACKAGE);
    s += "\"},\"wifi\":{\"rssi\":"; s += String(WiFi.RSSI());
    s += "},\"gateway\":{\"connected\":"; s += gateway.isConnected() ? "true" : "false";
    s += ",\"registered\":"; s += gateway.isRegistered() ? "true" : "false";
    s += ",\"beerId\":\""; s += jsonEscape(gateway.finishedBeerId());
    s += "\",\"assignmentId\":\""; s += jsonEscape(gateway.assignmentId());
    s += "\",\"measurementProtocol\":"; s += gateway.measurementProtocolV2() ? "2" : "1";
    s += ",\"rejectedMeasurementCount\":"; s += String(gateway.rejectedMeasurementCount());
    s += ",\"lastRejectedSequence\":"; s += String(gateway.lastRejectedSequence());
    s += ",\"lastRejectionCode\":\""; s += jsonEscape(gateway.lastRejectionCode()); s += "\"}";

    s += ",\"temperature\":{\"attempted\":"; s += temperatureAttempted ? "true" : "false";
    s += ",\"ready\":"; s += temperatureReady ? "true" : "false";
    s += ",\"ambientId\":\""; s += sensorIdString(temperature.getAmbientSensorId()); s += "\"";
    s += ",\"beerId\":\""; s += sensorIdString(temperature.getBeerSensorId()); s += "\"";
    s += ",\"ambientConnected\":"; s += ambient.connection == SensorConnectionState::CONNECTED ? "true" : "false";
    s += ",\"beerConnected\":"; s += beer.connection == SensorConnectionState::CONNECTED ? "true" : "false";
    s += ",\"ambientMeasurementValid\":"; s += ambient.hasCurrentMeasurement() ? "true" : "false";
    s += ",\"beerMeasurementValid\":"; s += beer.hasCurrentMeasurement() ? "true" : "false";
    s += ",\"ambientC\":";
    if (ambient.hasCurrentMeasurement()) s += String(ambient.currentTemperature(), 2); else s += "null";
    s += ",\"beerC\":";
    if (beer.hasCurrentMeasurement()) s += String(beer.currentTemperature(), 2); else s += "null";
    s += ",\"detectedDeviceCount\":"; s += String(temperature.getDetectedDeviceCount());
    s += ",\"lastBusScanMs\":"; s += String(temperature.getLastBusScanMs());
    s += ",\"busScanState\":\"";
    s += !temperature.hasBusScan() ? "UNKNOWN" : temperature.isBusScanFresh() ? "RECENT" : "HISTORICAL";
    s += '"';
    s += ",\"conversionInProgress\":"; s += temperature.isConversionInProgress() ? "true" : "false";
    s += ",\"ambientHealth\":"; appendTemperatureHealth(s, ambient, now);
    s += ",\"beerHealth\":"; appendTemperatureHealth(s, beer, now);
    s += ",\"devices\":[";

    bool firstDevice = true;
    const int detectedCount = temperature.getDetectedDeviceCount();
    for (int i = 0; i < detectedCount; ++i) {
        DeviceAddress address;
        if (!temperature.getDetectedAddress(i, address)) continue;
        TemperatureSensorId id = sensorIdFromAddress(address);
        if (!firstDevice) s += ',';
        s += "{\"address\":\""; s += sensorIdString(id); s += "\"";
        s += ",\"role\":\"";
        if (!ambient.assignmentError && ambient.configured && temperature.getAmbientSensorId().equals(id)) s += "AMBIENT";
        else if (!beer.assignmentError && beer.configured && temperature.getBeerSensorId().equals(id)) s += "BEER";
        else s += "UNKNOWN";
        s += "\"}";
        firstDevice = false;
    }
    s += ']';
    s += '}';

    s += ",\"pressure\":{\"available\":"; s += pressureAvailable ? "true" : "false";
    s += ",\"attempted\":"; s += pressureAttempted ? "true" : "false";
    s += ",\"ready\":"; s += pressureReady ? "true" : "false";
    s += ",\"pa\":";
    if (pressureReady) s += String(pressure.getPressurePa(), 2); else s += "null";
    s += ",\"error\":\"";
    if (!pressureAvailable) s += "INITIALIZATION_FAILED";
    else if (pressureAttempted && !pressureReadValid) s += pressure.getLastReadErrorName();
    else if (pressureAttempted && !pressureReady) s += "MEASUREMENT_UNAVAILABLE";
    s += "\"}";

    s += ",\"errors\":[";
    bool firstError = true;
    if (ambient.assignmentError) appendError(s, firstError, String("Ambient-Zuordnung: ") + ambient.assignmentError);
    else if (!ambient.configured) appendError(s, firstError, "Ambient-Temperatursensor nicht konfiguriert");
    if (beer.assignmentError) appendError(s, firstError, String("Bier-Zuordnung: ") + beer.assignmentError);
    else if (!beer.configured) appendError(s, firstError, "Bier-Temperatursensor nicht konfiguriert");
    if (ambient.lastError) appendError(s, firstError, String("Ambient-Messung: ") + ambient.lastError);
    if (beer.lastError) appendError(s, firstError, String("Bier-Messung: ") + beer.lastError);
    if (ambient.connection == SensorConnectionState::DISCONNECTED) appendError(s, firstError, "Ambient-Sensor nicht erreichbar");
    if (beer.connection == SensorConnectionState::DISCONNECTED) appendError(s, firstError, "Biersensor nicht erreichbar");
    if (!pressureAvailable) appendError(s, firstError, "Drucksensor nicht verfügbar");
    else if (pressureAttempted && !pressureReadValid) appendError(s, firstError, String("Druckmessung fehlgeschlagen: ") + pressure.getLastReadErrorName());
    else if (pressureAttempted && !pressureReady) appendError(s, firstError, "Kein aktueller Druckmesswert");
    s += "]}";

    return s;
}
String jsonEscape(const String& input)
{
    static const char hex[] = "0123456789abcdef";
    String output;
    for (size_t i = 0; i < input.length(); ++i) {
        const unsigned char c = static_cast<unsigned char>(input[i]);
        if (c == '\\' || c == '"') { output += '\\'; output += static_cast<char>(c); }
        else if (c < 0x20) { output += "\\u00"; output += hex[c >> 4]; output += hex[c & 0x0F]; }
        else output += static_cast<char>(c);
    }
    return output;
}
}

ConfigHttpServer::ConfigHttpServer(SensorConfigService& config, DeviceIdentity& identity,
    MeasurementSession& session, ServerClient& gateway,
    TemperatureSensor& temperatureSensor, PressureSensor& pressureSensor)
 : _config(config), _identity(identity), _session(session), _gateway(gateway),
   _temperatureSensor(temperatureSensor), _pressureSensor(pressureSensor), _server(PORT) {}

void ConfigHttpServer::begin() {}

void ConfigHttpServer::update()
{
    if (WiFi.status() != WL_CONNECTED) { if (_started) { _server.end(); _started = false; resetClient(); } return; }
    if (!_started) { _server.begin(); _started = true; LOG(INFO, "Configuration", "CONFIG_HTTP_SERVER_STARTED,%s,%u", WiFi.localIP().toString().c_str(), static_cast<unsigned>(PORT)); }
    if (!_client) { _client = _server.available(); if (_client) _lastActivityMs = millis(); return; }
    size_t budget = BYTE_BUDGET;
    while (budget-- && _client.available()) {
        char ch = static_cast<char>(_client.read()); _lastActivityMs = millis();
        if (!_headersComplete) { _headers += ch; if (_headers.length() > MAX_HEADERS) { respond(413,"application/json","{\"success\":false,\"error\":\"headers too large\"}"); return; }
            if (_headers.endsWith("\r\n\r\n")) { _headersComplete = true; int p = _headers.indexOf("Content-Length:"); if (p >= 0) _contentLength = static_cast<size_t>(_headers.substring(p + 15).toInt()); if (_contentLength > MAX_BODY) { respond(413,"application/json","{\"success\":false,\"error\":\"body too large\"}"); return; } }
        } else if (_body.length() < _contentLength) _body += ch;
    }
    if (_headersComplete && _body.length() >= _contentLength) processRequest();
    else if (millis() - _lastActivityMs > 1500) resetClient();
}

void ConfigHttpServer::processRequest()
{
    const int end = _headers.indexOf(" HTTP/"); const String request = end > 0 ? _headers.substring(0,end) : "";
    if (request == "GET /") respond(200,"text/html; charset=utf-8",CONFIG_PAGE);
    else if (request == "GET /api/config") respond(200,"application/json",configJson(_config.get()));
    else if (request == "GET /api/device") respond(200,"application/json",String("{\"deviceId\":\"") + jsonEscape(_identity.getDeviceId()) + "\",\"deviceName\":\"" + jsonEscape(_identity.getDeviceName()) + "\"}");
    else if (request == "GET /api/status") respond(200,"application/json",statusJson(_session, _gateway, _temperatureSensor, _pressureSensor));
    else if (request == "POST /api/temperature/scan") {
        if (_session.getState() != MeasurementState::IDLE) {
            respond(409,"application/json","{\"success\":false,\"error\":\"measurement session must be IDLE\"}");
        } else if (_temperatureSensor.isConversionInProgress()) {
            respond(409,"application/json","{\"success\":false,\"error\":\"temperature conversion in progress\"}");
        } else {
            if (_temperatureSensor.requestDiscovery())
                respond(200,"application/json","{\"success\":true}");
            else
                respond(409,"application/json","{\"success\":false,\"error\":\"temperature discovery in progress\"}");
        }
    } else if (request == "POST /api/temperature/reset") {
        if (_session.getState() != MeasurementState::IDLE) {
            respond(409,"application/json","{\"success\":false,\"error\":\"measurement session must be IDLE\"}");
        } else if (_temperatureSensor.isConversionInProgress()) {
            respond(409,"application/json","{\"success\":false,\"error\":\"temperature conversion in progress\"}");
        } else if (!_temperatureSensor.resetSensorAssignments()) {
            respond(500,"application/json","{\"success\":false,\"error\":\"temperature sensor assignments could not be cleared\"}");
        } else {
            respond(200,"application/json","{\"success\":true,\"changed\":true}");
        }
    } else if (request == "PUT /api/log-level") {
        SensorConfig candidate = _config.get();
        if (!parseLogLevelRequest(_body, candidate.logLevel)) {
            respond(400, "application/json", "{\"success\":false,\"error\":\"level must be DEBUG, INFO, WARN or ERROR\"}");
        } else {
            const char* error = nullptr;
            const auto result = _config.update(candidate, error);
            if (result == SensorConfigUpdateResult::STORAGE_ERROR)
                respond(500, "application/json", "{\"success\":false,\"error\":\"storage verification failed\"}");
            else
                respond(200, "application/json", result == SensorConfigUpdateResult::CHANGED ?
                    "{\"success\":true,\"changed\":true}" : "{\"success\":true,\"changed\":false}");
        }
    } else if (request == "POST /api/config") {
        if (_session.getState() != MeasurementState::IDLE) { respond(409,"application/json","{\"success\":false,\"error\":\"measurement session must be IDLE\"}"); return; }
        SensorConfig candidate = _config.get(); String parseError;
        if (!parseConfig(_body,candidate,parseError)) { respond(400,"application/json",String("{\"success\":false,\"error\":\"") + jsonEscape(parseError) + "\"}"); return; }
        const char* error = nullptr; auto result = _config.update(candidate,error);
        if (result == SensorConfigUpdateResult::STORAGE_ERROR) respond(500,"application/json","{\"success\":false,\"error\":\"storage verification failed\"}");
        else respond(200,"application/json",result == SensorConfigUpdateResult::CHANGED ? "{\"success\":true,\"changed\":true}" : "{\"success\":true,\"changed\":false}");
    } else if (request == "PUT /api/device/name") {
        String name;
        if (!parseDeviceName(_body, name)) { respond(400,"application/json","{\"success\":false,\"error\":\"name must be a string in a valid JSON object\"}"); return; }
        auto result = _identity.updateDeviceName(name);
        if (result == DeviceIdentity::NameUpdateResult::INVALID) respond(400,"application/json","{\"success\":false,\"error\":\"name is empty, invalid, or too long\"}");
        else if (result == DeviceIdentity::NameUpdateResult::STORAGE_ERROR) respond(500,"application/json","{\"success\":false,\"error\":\"storage verification failed\"}");
        else { if (result == DeviceIdentity::NameUpdateResult::CHANGED) _gateway.requestReconnect(); respond(200,"application/json",result == DeviceIdentity::NameUpdateResult::CHANGED ? "{\"success\":true,\"changed\":true}" : "{\"success\":true,\"changed\":false}"); }
    } else respond(404,"application/json","{\"success\":false,\"error\":\"not found\"}");
}

void ConfigHttpServer::respond(int status, const char* type, const String& body)
{
    _client.print("HTTP/1.1 "); _client.print(status); _client.println(status==200?" OK":status==400?" Bad Request":status==409?" Conflict":status==413?" Payload Too Large":status==500?" Internal Server Error":" Not Found");
    _client.print("Content-Type: "); _client.println(type); _client.print("Content-Length: "); _client.println(body.length()); _client.println("Connection: close\r\n"); _client.print(body); _client.stop(); resetClient();
}
void ConfigHttpServer::resetClient() { if (_client) _client.stop(); _client = WiFiClient(); _headers=""; _body=""; _contentLength=0; _headersComplete=false; }
