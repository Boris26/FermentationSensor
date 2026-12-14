"""Targeted checks for central temperature diagnostics and VictoriaLogs logging."""
from pathlib import Path
import unittest

ROOT = Path(__file__).parents[1]
TEMP_H = (ROOT / "include/sensors/TemperatureSensor.h").read_text()
TEMP = (ROOT / "src/sensors/TemperatureSensor.cpp").read_text()
CLIENT_H = (ROOT / "include/network/ServerClient.h").read_text()
CLIENT = (ROOT / "src/network/ServerClient.cpp").read_text()
COORDINATOR = (ROOT / "src/app/SensorSessionCoordinator.cpp").read_text()
LOGGER_H = (ROOT / "include/network/RemoteLogger.h").read_text()
LOGGER = (ROOT / "src/network/RemoteLogger.cpp").read_text()


class TemperatureWebSocketDiagnosticsTests(unittest.TestCase):
    def test_old_gateway_diagnostic_payload_is_removed(self):
        self.assertNotIn("sendTemperatureSensorDiagnostic", CLIENT_H)
        self.assertNotIn("SENSOR_DIAGNOSTIC_EVENT", CLIENT)

    def test_temperature_failures_are_sent_to_central_logger(self):
        self.assertIn('LOG(ERROR, "TemperatureSensor"', COORDINATOR)
        self.assertIn("TEMPERATURE_SENSOR_FAILED", COORDINATOR)
        self.assertIn("RemoteLogger", LOGGER_H)

    def test_victoria_contract(self):
        self.assertIn("application/stream+json", LOGGER)
        self.assertIn("POST ", LOGGER)
        self.assertIn("insert/jsonline", LOGGER)
        self.assertIn("SYSTEM_START", LOGGER)
        self.assertIn("ESP.getFreeHeap", LOGGER)

    def test_separate_roles_and_first_attempt_state_change(self):
        self.assertIn("AMBIENT", COORDINATOR)
        self.assertIn("BEER", COORDINATOR)
        self.assertIn("_ambientDiagnosticUpdatePending", TEMP_H)
        self.assertIn("_beerDiagnosticUpdatePending", TEMP_H)

    def test_websocket_payloads_are_debug_only(self):
        for line in CLIENT.splitlines():
            if "WS_TX " in line or "WS_RX " in line:
                self.assertIn('LOG(DEBUG, "WebSocket"', line)
        self.assertIn("document.tokenCount() == knownTokens", CLIENT)


if __name__ == "__main__":
    unittest.main()
