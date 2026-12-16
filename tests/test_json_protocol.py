"""Behavioral JSON schema/atomicity tests against verbatim production entry points."""
from pathlib import Path
import copy
import json
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
ARDUINO = r'''
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
class String {
    std::string value;
public:
    String()=default;
    String(const char* text):value(text) {}
    String(uint32_t number):value(std::to_string(number)) {}
    String(float number, int):value(std::to_string(number)) {}
    size_t length() const { return value.size(); }
    bool isEmpty() const { return value.empty(); }
    const char* c_str() const { return value.c_str(); }
    char operator[](size_t i) const { return value[i]; }
    String& operator+=(char c) { value+=c; return *this; }
    String& operator+=(const String& s) { value+=s.value; return *this; }
    bool operator==(const String& s) const { return value==s.value; }
    bool operator!=(const String& s) const { return value!=s.value; }
    friend String operator+(String a,const String& b) { return a+=b; }
};
extern unsigned long nowMs;
inline unsigned long millis() { return nowMs; }
struct SerialStub { template<class... T> void print(T...) {} template<class... T> void println(T...) {} };
extern SerialStub Serial;
'''
PREFIX = r'''
#include "Arduino.h"
#include "network/Log.h"
#include "network/BoundedJson.h"
#include "control/SerialHeatingActuator.h"
#include "control/TemperatureController.h"
#include "session/MeasurementSession.h"
#include "config/SensorConfig.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <sstream>
#include <string>
unsigned long nowMs=100;
SerialStub Serial;
constexpr size_t MAX_BODY=2048;
String jsonEscape(const String& input);
class ServerClient {
public:
    bool _measurementProtocolV2=false, _hasMeasurementRejection=false;
    String _assignmentId, _pendingAssignmentId, _measurementAcknowledgementAssignmentId;
    String _pendingTemperatureRequestAssignmentId, _measurementRejectionAssignmentId, _measurementRejectionCode;
    uint32_t _measurementRejectionSequence=0, _rejectedMeasurementCount=0, _lastRejectedSequence=0;
    String _lastRejectionCode;
    bool measurementProtocolV2() const { return _measurementProtocolV2; }
    const String& assignmentId() const { return _assignmentId; }
    static bool isSafeAssignmentId(const String&);
    static constexpr size_t MAX_WEBSOCKET_MESSAGE_SIZE=256;
    bool _connected=true;
    bool _registered=true,_hasMeasurementAcknowledgement=false,_registrationEstablished=false;
    uint32_t _measurementAcknowledgementSequence=17;
    bool _hasPendingMeasurementAssignment=false,_assignmentAcknowledgementRequired=false;
    String _pendingMeasurementAssignment="unchanged",_pendingTemperatureRequest,_lastTemperatureRequest;
    uint8_t _failedConnectionCycles=5,_pendingStopMeasurementRequests=3;
    bool _hasTemperatureControlSequence=true,_hasPendingTemperatureControlState=false;
    uint32_t _latestTemperatureControlSequence=10,_connectionGeneration=7;
    TemperatureControlState _pendingTemperatureControlState;
    unsigned busy=0;
    void handleMessage(const String&);
    bool takeTemperatureControlState(TemperatureControlState&);
    void logInvalidMessage(const char*);
    bool _invalidMessageLogged=false;
    unsigned long _lastInvalidMessageMs=0;
    static bool isSafeFinishedBeerId(const String&);
    void queueMeasurementAssignment(const String&,bool,const String& = "");
    void sendTemperatureRequestError(const String&,const char*) { ++busy; }
    std::string snapshot() const {
        std::ostringstream out;
        out<<_registered<<_hasMeasurementAcknowledgement<<_registrationEstablished<<_measurementAcknowledgementSequence
           <<_hasPendingMeasurementAssignment<<_assignmentAcknowledgementRequired<<_pendingMeasurementAssignment.c_str()
           <<_pendingTemperatureRequest.c_str()<<_lastTemperatureRequest.c_str()<<unsigned(_failedConnectionCycles)
           <<unsigned(_pendingStopMeasurementRequests)<<_hasTemperatureControlSequence<<_hasPendingTemperatureControlState
           <<_latestTemperatureControlSequence<<_connectionGeneration<<_pendingTemperatureControlState.sequence
           <<_pendingTemperatureControlState.controlEnabled<<_pendingTemperatureControlState.targetTemperatureValid
           <<_pendingTemperatureControlState.targetTemperatureC<<_pendingTemperatureControlState.receivedAtMs<<busy;
        return out.str();
    }
};
'''
HARNESS = r'''
int main(int argc,char** argv) {
    assert(argc==2); const std::string mode=argv[1];
    std::string input((std::istreambuf_iterator<char>(std::cin)),std::istreambuf_iterator<char>());
    if(mode=="http-config") {
        SensorConfig config=SensorConfig::defaults(); config.sampleIntervalMs=777;
        SensorConfig original=config;
        String error;
        bool accepted=parseConfig(String(input.c_str()),config,error);
        if(!accepted) assert(config==original);
        else assert(config.sampleIntervalMs==100 && config.temperatureControlStateMaxAgeMs==60000);
        std::cout<<(accepted ? "valid" : "invalid");
    } else if(mode=="http-temperature-config") {
        SensorConfig config=SensorConfig::defaults();
        config.temperatureSampleIntervalSeconds=45;
        config.temperatureSupportIntervalMinutes=480;
        String error;
        if(!parseConfig(String(input.c_str()),config,error)) {
            assert(config.temperatureSampleIntervalSeconds==45 && config.temperatureSupportIntervalMinutes==480);
            std::cout<<"invalid";
        } else std::cout<<configJson(config).c_str();
    } else if(mode=="http-name") {
        String name="unchanged";
        bool accepted=parseDeviceName(String(input.c_str()),name);
        if(!accepted) assert(name=="unchanged");
        std::cout<<(accepted ? name.c_str() : "invalid");
    } else if(mode=="json-escape") {
        std::cout<<jsonEscape(String(input.c_str())).c_str();
    } else if(mode=="invalid-message" || mode=="invalid-registration") {
        ServerClient client;
        if(mode=="invalid-registration") client._registered=false;
        const auto snapshot=client.snapshot();
        client.handleMessage(String(input.c_str()));
        assert(client.snapshot()==snapshot);
    } else if(mode=="websocket-log") {
        Log::setMinimum(LogLevel::DEBUG);
        Log::output().sink = [](void*, LogLevel level, const char* component, const char* message) {
            if (level == LogLevel::DEBUG) std::cout << component << " " << message << "\n";
        };
        ServerClient client;
        client.handleMessage(String(input.c_str()));
    } else if(mode=="v2-request-context") {
        ServerClient client; client._registered=false;
        client.handleMessage("{\"type\":\"REGISTER_SENSOR_ACK\",\"measurementProtocol\":2,\"beerId\":\"A\"}");
        assert(!client._registered && !client._measurementProtocolV2);
        client.handleMessage("{\"type\":\"REGISTER_SENSOR_ACK\",\"measurementProtocol\":2,\"beerId\":\"A\",\"assignmentId\":\"1\"}");
        assert(client._registered && client._measurementProtocolV2 && client._pendingAssignmentId=="1");
        client._assignmentId=client._pendingAssignmentId;
        client.handleMessage("{\"type\":\"REQUEST_TEMPERATURE_MEASUREMENT\",\"requestId\":\"12345678-1234-1234-1234-123456789abc\",\"assignmentId\":\"2\"}");
        assert(client._pendingTemperatureRequest.isEmpty() && client.busy==1);
        client.handleMessage("{\"type\":\"REQUEST_TEMPERATURE_MEASUREMENT\",\"requestId\":\"12345678-1234-1234-1234-123456789abc\",\"assignmentId\":\"1\"}");
        assert(client._pendingTemperatureRequestAssignmentId=="1" && !client._pendingTemperatureRequest.isEmpty());
    } else if(mode=="message-order") {
        ServerClient client; client._registered=false;
        client.handleMessage("{\"beerId\":\"A\",\"type\":\"REGISTER_SENSOR_ACK\"}");
        assert(client._registered && client._registrationEstablished && client._pendingMeasurementAssignment=="A");
        assert(client._hasPendingMeasurementAssignment && !client._assignmentAcknowledgementRequired);
        client._hasPendingMeasurementAssignment=false;
        client.handleMessage("{\"beerId\":\"B\",\"type\":\"ASSIGN_MEASUREMENT\"}");
        assert(client._pendingMeasurementAssignment=="B" && client._assignmentAcknowledgementRequired);
        client.handleMessage("{\"sequence\":4294967295,\"type\":\"MEASUREMENT_ACK\"}");
        assert(client._hasMeasurementAcknowledgement && client._measurementAcknowledgementSequence==UINT32_MAX);
        client.handleMessage("{\"type\":\"MEASUREMENT_ACK\",\"sequence\":0}");
        assert(client._measurementAcknowledgementSequence==0);
        client.handleMessage("{\"requestId\":\"12345678-1234-1234-1234-123456789abc\",\"type\":\"REQUEST_TEMPERATURE_MEASUREMENT\"}");
        assert(client._pendingTemperatureRequest=="12345678-1234-1234-1234-123456789abc");
        client.handleMessage("{\"type\":\"STOP_MEASUREMENT\"}");
        assert(client._pendingStopMeasurementRequests==4);
        client._registered=false;
        client.handleMessage("{\"type\":\"REGISTER_SENSOR_ACK\"}");
        assert(client._pendingMeasurementAssignment.isEmpty());
    } else if(mode=="heating-path") {
        std::string log;
        Log::output().context = &log;
        Log::output().sink = [](void* context, LogLevel level, const char* component, const char* message) {
            if (level < LogLevel::INFO) return;
            *static_cast<std::string*>(context) += std::string(component) + " " + message + "\n";
        };

        ServerClient client;
        client._registered = false;
        client._hasTemperatureControlSequence = false;
        SerialHeatingActuator actuator;
        TemperatureController controller(actuator);
        MeasurementSession session;
        actuator.begin();
        controller.begin();
        session.begin();
        const auto runLoop = [&](const char* json) {
            client.handleMessage(json);
            controller.setGatewaySession(client._connectionGeneration, client._connected && client._registered);
            TemperatureControlState state;
            const bool received = client.takeTemperatureControlState(state);
            if (received) assert(controller.setControlState(state));
            controller.setBeerTemperature(21.5, true, nowMs);
            controller.update(nowMs, !session.isRunning(), client._connected && client._registered);
            return received;
        };

        assert(!runLoop(input.c_str())); // Unregistered gateway frames cannot reach the actuator.
        assert(!runLoop("{\"type\":\"REGISTER_SENSOR_ACK\"}"));
        assert(runLoop(input.c_str())); // One valid grant while the session is idle.
        const std::string inactive = log;
        assert(inactive.find("reason=MEASUREMENT_INACTIVE") != std::string::npos);
        assert(inactive.find("HeatingActuator [SHADOW] Heating ON") == std::string::npos);

        // A periodic grant with a fresh sequence still cannot heat a stopped session.
        nowMs += 15000;
        const char* renewed = "{\"type\":\"TEMPERATURE_CONTROL_STATE\",\"sequence\":11,\"controlEnabled\":true,\"targetTemperature\":40}";
        assert(runLoop(renewed));
        assert(log == inactive && !controller.isHeatingRequested());

        nowMs += 30000;
        assert(!runLoop(renewed));
        assert(log == inactive && !controller.isHeatingRequested());

        nowMs += 30001; // The duplicate did not refresh the original grant.
        session.handleButtonPress();
        assert(!runLoop(renewed) && !controller.isHeatingRequested());
        assert(log.find("reason=CONTROL_STATE_EXPIRED") != std::string::npos);

        assert(runLoop("{\"type\":\"TEMPERATURE_CONTROL_STATE\",\"sequence\":12,\"controlEnabled\":true,\"targetTemperature\":40}"));
        assert(controller.isHeatingRequested());
        assert(log.find("TemperatureController Heating requested: ON, current=21.5°C, target=40.0°C") != std::string::npos);
        assert(log.find("HeatingActuator [SHADOW] Heating ON") != std::string::npos);
        const std::string heating = log;
        ++nowMs;
        assert(runLoop("{\"type\":\"TEMPERATURE_CONTROL_STATE\",\"sequence\":13,\"controlEnabled\":true,\"targetTemperature\":40}"));
        assert(log == heating);

        session.handleButtonPress(); // Pausing immediately cancels an active request.
        assert(!runLoop(renewed) && !controller.isHeatingRequested());
        assert(log.find("HeatingActuator [SHADOW] Heating OFF physical_heating=false initial=false") != std::string::npos);
        assert(log.find("TemperatureController Heating requested: OFF, current=21.5°C, target=40.0°C, heating_requested=OFF, control_enabled=true, sequence=13, reason=MEASUREMENT_INACTIVE") != std::string::npos);
    } else if(mode=="control-sequence") {
        ServerClient client; client._hasTemperatureControlSequence=false;
        client.handleMessage("{\"sequence\":10,\"controlEnabled\":false,\"targetTemperature\":20,\"type\":\"TEMPERATURE_CONTROL_STATE\"}");
        assert(client._hasPendingTemperatureControlState && !client._pendingTemperatureControlState.controlEnabled);
        assert(client._pendingTemperatureControlState.receivedAtMs==100 && client._pendingTemperatureControlState.connectionGeneration==7);
        nowMs=200;
        client.handleMessage("{\"type\":\"TEMPERATURE_CONTROL_STATE\",\"sequence\":9,\"targetTemperature\":20,\"controlEnabled\":true}");
        assert(client._pendingTemperatureControlState.sequence==10 && client._pendingTemperatureControlState.receivedAtMs==100);
        client.handleMessage("{\"type\":\"TEMPERATURE_CONTROL_STATE\",\"sequence\":10,\"targetTemperature\":20,\"controlEnabled\":true}");
        assert(!client._pendingTemperatureControlState.controlEnabled && client._pendingTemperatureControlState.receivedAtMs==100);
        client.handleMessage("{\"type\":\"TEMPERATURE_CONTROL_STATE\",\"sequence\":11,\"targetTemperature\":20,\"controlEnabled\":true}");
        assert(client._pendingTemperatureControlState.sequence==11 && client._pendingTemperatureControlState.controlEnabled);
        assert(client._pendingTemperatureControlState.receivedAtMs==200);
        client._hasTemperatureControlSequence=false; client._connectionGeneration=8;
        client.handleMessage("{\"type\":\"TEMPERATURE_CONTROL_STATE\",\"sequence\":0,\"targetTemperature\":null,\"controlEnabled\":false}");
        assert(client._pendingTemperatureControlState.sequence==0 && !client._pendingTemperatureControlState.targetTemperatureValid);
        assert(client._pendingTemperatureControlState.connectionGeneration==8);
    } else assert(false);
}
'''


def valid_config():
    return {
        "version": 1,
        "diagnostics": {"events": True, "rawPressure": False},
        "remoteLoggingEnabled": True,
        "remoteLoggingUrl": "http://logger/insert/jsonline",
        "extendedRemoteLogging": False,
        "pressure": {"sampleIntervalMs": 100, "calibrationMs": 300000,
                     "minTriggerDeltaPa": 0.5, "noiseFactor": 5.0, "releaseFactor": 0.4,
                     "minDurationMs": 100, "maxDurationMs": 1000, "refractoryMs": 500,
                     "baselineTrackingAlpha": 0.001},
        "aggregation": {"windowMs": 60000},
        "temperature": {"sendDeltaC": 1.0, "temperatureHysteresisC": 0.5,
                        "minimumHeatingOnTimeSeconds": 30, "minimumHeatingOffTimeSeconds": 30,
                        "temperatureMeasurementMaxAgeMs": 180000, "temperatureControlStateMaxAgeMs": 60000},
    }


class JsonProtocolTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.directory.cleanup)
        directory = Path(cls.directory.name)
        (directory / "Arduino.h").write_text(ARDUINO)
        server = (ROOT / "src/network/ServerClient.cpp").read_text()
        http = (ROOT / "src/network/ConfigHttpServer.cpp").read_text()
        def section(source, start, end): return source[source.index(start):source.index(end)]
        canonical_start = server.index("bool isCanonicalRequestId(")
        canonical_end = server.index("\n}\n}\n\nsize_t", canonical_start) + 2
        body = "".join([
            server[canonical_start:canonical_end], "\n",
            section(server, "void ServerClient::queueMeasurementAssignment(", "bool ServerClient::takeMeasurementAssignment("),
            section(server, "void ServerClient::handleMessage(", "bool ServerClient::sendMeasurement("),
            section(server, "bool ServerClient::takeTemperatureControlState(", "void ServerClient::clearTemperatureControlState("),
            section(http, "bool readLogLevel(", "const char* measurementStateName("),
            section(http, "String jsonEscape(const String& input)\n{", "\n}\n\nConfigHttpServer::ConfigHttpServer"),
        ])
        source = directory / "protocol.cpp"
        source.write_text(PREFIX + body + HARNESS)
        cls.executable = directory / "protocol"
        subprocess.run([
            "g++", "-std=c++14", "-Wall", "-Wextra", "-Werror", "-I", str(directory),
            "-I", str(ROOT / "include"), str(source), str(ROOT / "src/network/BoundedJson.cpp"),
            str(ROOT / "src/config/SensorConfig.cpp"),
            str(ROOT / "src/control/TemperatureController.cpp"), str(ROOT / "src/control/SerialHeatingActuator.cpp"),
            str(ROOT / "src/session/MeasurementSession.cpp"), "-o", str(cls.executable),
        ], check=True)

    def run_mode(self, mode, text=""):
        return subprocess.run([str(self.executable), mode], input=text.encode(),
                              capture_output=True, check=True, timeout=5).stdout.decode()

    def test_websocket_debug_payload_omits_unknown_fields(self):
        message = {"type":"TEMPERATURE_CONTROL_STATE", "sequence":11,
                   "controlEnabled":True, "targetTemperature":20}
        expected = json.dumps(message)
        self.assertIn("WebSocket WS_RX TEXT", self.run_mode("websocket-log", expected))
        self.assertIn(expected, self.run_mode("websocket-log", expected))
        message["nested"] = {"token": "private-value"}
        protected = self.run_mode("websocket-log", json.dumps(message))
        self.assertIn("[omitted:", protected)
        self.assertNotIn("private-value", protected)

    def test_existing_messages_accept_any_field_order(self): self.run_mode("message-order")
    def test_v2_registration_and_request_require_matching_revision(self): self.run_mode("v2-request-context")
    def test_control_sequence_and_connection_generation_survive_parser_change(self): self.run_mode("control-sequence")

    def test_websocket_grant_reaches_shadow_actuator_only_with_active_measurement(self):
        self.run_mode("heating-path", json.dumps({
            "controlEnabled": True, "targetTemperature": 40.0, "type": "TEMPERATURE_CONTROL_STATE", "sequence": 10,
        }))

    def test_malformed_messages_never_mutate_state(self):
        for text in ('{"type":"STOP_MEASUREMENT",', '{"type":"STOP_MEASUREMENT"}garbage',
                     '{"type":"STOP_MEASUREMENT","x":trueXYZ}',
                     '{"type":"STOP_MEASUREMENT","type":"ASSIGN_MEASUREMENT","beerId":"B"}',
                     '{"type":"STOP_MEASUREMENT","\\u0074ype":"STOP_MEASUREMENT"}',
                     '{"type":"STOP_MEASUREMENT","x":{"k":1,"k":2}}',
                     '{"type":"STOP_MEASUREMENT","padding":"'+('x'*256)+'"}'):
            with self.subTest(text=text): self.run_mode("invalid-message", text)

    def test_nested_or_wrong_typed_required_fields_do_not_mutate_state(self):
        for value in (
            {"type": True}, {"type": "MEASUREMENT_ACK"},
            {"type": "MEASUREMENT_ACK", "sequence": "12"},
            {"type": "MEASUREMENT_ACK", "sequence": True},
            {"type": "MEASUREMENT_ACK", "sequence": 12.0},
            {"type": "MEASUREMENT_ACK", "other": {"sequence": 12}},
            {"type": "ASSIGN_MEASUREMENT", "beerId": 12},
            {"type": "ASSIGN_MEASUREMENT", "other": {"beerId": "B"}},
            {"type": "REQUEST_TEMPERATURE_MEASUREMENT", "requestId": False},
        ):
            with self.subTest(value=value): self.run_mode("invalid-message", json.dumps(value))

    def test_control_schema_rejects_missing_or_wrong_types_atomically(self):
        valid = {"type": "TEMPERATURE_CONTROL_STATE", "sequence": 11,
                 "controlEnabled": True, "targetTemperature": 20.0}
        for field in ("sequence", "controlEnabled", "targetTemperature"):
            value = dict(valid); del value[field]
            self.run_mode("invalid-message", json.dumps(value))
        for field, wrong in (("sequence", True), ("sequence", "11"), ("sequence", -1),
                             ("sequence", 11.0), ("controlEnabled", 1), ("controlEnabled", "true"),
                             ("targetTemperature", "20"), ("targetTemperature", True),
                             ("targetTemperature", {"value": 20})):
            value = dict(valid); value[field] = wrong
            with self.subTest(field=field,wrong=wrong): self.run_mode("invalid-message", json.dumps(value))
        self.run_mode("invalid-message", '{"type":"TEMPERATURE_CONTROL_STATE","sequence":11,"controlEnabled":trueXYZ,"targetTemperature":20}')
        self.run_mode("invalid-message", '{"type":"TEMPERATURE_CONTROL_STATE","sequence":11,"controlEnabled":true,"targetTemperature":1e999}')

    def test_registration_absent_and_malformed_assignment_are_distinct(self):
        for wrong in (None, "", 42, False, {"value": "B"}):
            self.run_mode("invalid-registration", json.dumps({"type":"REGISTER_SENSOR_ACK","beerId":wrong}))

    def test_nested_configuration_is_valid_and_order_independent(self):
        payload = valid_config()
        self.assertEqual(self.run_mode("http-config", json.dumps(payload)), "valid")
        payload = dict(reversed(list(payload.items())))
        for key in ("diagnostics", "pressure", "aggregation", "temperature"):
            payload[key] = dict(reversed(list(payload[key].items())))
        self.assertEqual(self.run_mode("http-config", json.dumps(payload)), "valid")

    def test_long_finite_configuration_number_keeps_protocol_compatibility(self):
        payload = json.dumps(valid_config())
        payload = payload.replace('"minTriggerDeltaPa": 0.5',
                                  '"minTriggerDeltaPa": 0.5' + ('0' * 1000), 1)
        self.assertLessEqual(len(payload), 2048)
        self.assertEqual(self.run_mode("http-config", payload), "valid")

    def test_invalid_configuration_never_changes_caller_config(self):
        baseline = valid_config()
        for field in ("version", "diagnostics", "pressure", "aggregation", "temperature", "remoteLoggingEnabled"):
            payload = copy.deepcopy(baseline); del payload[field]
            self.assertEqual(self.run_mode("http-config", json.dumps(payload)), "invalid")
        for path, wrong in ((('diagnostics','events'),"true"), (('pressure','sampleIntervalMs'),True),
                            (('pressure','sampleIntervalMs'),100.0), (('pressure','noiseFactor'),"5"),
                            (('temperature','minimumHeatingOnTimeSeconds'),None),
                            (('pressure','minDurationMs'),50000)):
            payload=copy.deepcopy(baseline); payload[path[0]][path[1]]=wrong
            with self.subTest(path=path,wrong=wrong):
                self.assertEqual(self.run_mode("http-config",json.dumps(payload)),"invalid")
        payload=copy.deepcopy(baseline)
        value=payload['pressure'].pop('sampleIntervalMs'); payload['other']={'sampleIntervalMs':value}
        self.assertEqual(self.run_mode("http-config",json.dumps(payload)),"invalid")
        text=json.dumps(baseline)
        for bad in (text[:-1], text+'garbage', text.replace('true','trueXYZ',1),
                    text[:-1]+',"version":1}',text+' '*(2049-len(text))):
            self.assertEqual(self.run_mode("http-config",bad),"invalid")

    def test_optional_temperature_intervals_round_trip_through_http(self):
        payload = valid_config()
        temperature = json.loads(self.run_mode("http-temperature-config", json.dumps(payload)))["temperature"]
        self.assertEqual((temperature["sampleIntervalSeconds"], temperature["supportIntervalMinutes"]), (45, 480))
        for seconds, minutes in ((5, 1), (30, 300), (3600, 10080)):
            payload["temperature"].update(sampleIntervalSeconds=seconds, supportIntervalMinutes=minutes)
            temperature = json.loads(self.run_mode("http-temperature-config", json.dumps(payload)))["temperature"]
            self.assertEqual((temperature["sampleIntervalSeconds"], temperature["supportIntervalMinutes"]), (seconds, minutes))
            self.assertEqual(temperature["sendDeltaC"], 1.0)

    def test_temperature_intervals_reject_invalid_types_and_ranges_atomically(self):
        for field, outside in (("sampleIntervalSeconds", (0, 4, 3601)), ("supportIntervalMinutes", (0, 10081))):
            for value in (*outside, -1, 4294967296, None, True, "30", 30.5):
                with self.subTest(field=field, value=value):
                    payload = valid_config()
                    payload["temperature"].update(sampleIntervalSeconds=60, supportIntervalMinutes=180)
                    payload["temperature"][field] = value
                    self.assertEqual(self.run_mode("http-temperature-config", json.dumps(payload)), "invalid")

    def test_protected_keys_are_decoded_keys_not_value_substrings(self):
        payload=valid_config(); payload['extra']={'ssid':'secret'}
        self.assertEqual(self.run_mode("http-config",json.dumps(payload)),"invalid")
        text=json.dumps(payload).replace('"ssid"','"\\u0073sid"')
        self.assertEqual(self.run_mode("http-config",text),"invalid")
        payload=valid_config(); payload['remoteLoggingUrl']='http://logger/"password"'
        self.assertEqual(self.run_mode("http-config",json.dumps(payload)),"valid")

    def test_device_name_requires_complete_typed_root_and_decodes_strings(self):
        for text in ('{"name":"new"}trailing', '{"name":"new",', '{"name":false}',
                     '{"other":{"name":"new"}}', '{"name":"a","name":"b"}',
                     '{"name":"a","\\u006eame":"b"}', '[{"name":"new"}]',
                     '{"name":"bad\\u0000name"}'):
            self.assertEqual(self.run_mode("http-name",text),"invalid")
        self.assertEqual(self.run_mode("http-name",'{"name":"Fermenter \\u00e4"}'),"Fermenter ä")
        long_trimmed=' '*100+'Fermenter'+' '*100
        self.assertEqual(self.run_mode("http-name",json.dumps({'name':long_trimmed})),long_trimmed)

    def test_json_output_escapes_all_control_bytes(self):
        text='"\\\n\r\t\b\f\x01'
        escaped=self.run_mode("json-escape",text)
        self.assertEqual(json.loads('"'+escaped+'"'),text)


if __name__ == "__main__": unittest.main()
