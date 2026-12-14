"""Architecture checks for temperature diagnostics and assignment actions."""
from pathlib import Path
import unittest

ROOT = Path(__file__).parents[1]
HTTP = (ROOT / "src/network/ConfigHttpServer.cpp").read_text()
PAGE = (ROOT / "src/network/ConfigPage.h").read_text()
TEMP_H = (ROOT / "include/sensors/TemperatureSensor.h").read_text()
TEMP = (ROOT / "src/sensors/TemperatureSensor.cpp").read_text()
STORE = (ROOT / "src/storage/TemperatureSensorStore.cpp").read_text()


class TemperatureDiagnosticsTests(unittest.TestCase):
    def test_status_distinguishes_stored_and_live_sensor_state(self):
        for expected in (
            "ambientId", "beerId", "ambientConnected", "beerConnected",
            "ambientMeasurementValid", "beerMeasurementValid", "ambientC", "beerC",
            "detectedDeviceCount", "lastBusScanMs", "devices", "role",
        ):
            self.assertIn(expected, HTTP)

    def test_status_lists_all_detected_addresses_and_roles(self):
        self.assertIn("getDetectedDeviceCount()", TEMP_H)
        self.assertIn("getDetectedAddress", TEMP_H)
        self.assertIn("AMBIENT", HTTP)
        self.assertIn("BEER", HTTP)
        self.assertIn("UNKNOWN", HTTP)

    def test_manual_scan_and_reset_endpoints_are_idle_guarded(self):
        self.assertIn("POST /api/temperature/scan", HTTP)
        self.assertIn("POST /api/temperature/reset", HTTP)
        self.assertGreaterEqual(HTTP.count("MeasurementState::IDLE"), 3)
        self.assertIn("isConversionInProgress()", HTTP)

    def test_reset_only_clears_temperature_assignments_in_memory_and_nvs(self):
        self.assertIn("clearAmbientSensor", TEMP)
        self.assertIn("clearBeerSensor", TEMP)
        self.assertIn("loadAssignments();", TEMP)
        self.assertIn("_measurementAttempted = false", TEMP)
        self.assertIn("clearAmbientSensor", STORE)
        self.assertIn("clearBeerSensor", STORE)

    def test_reset_does_not_use_factory_reset(self):
        reset = TEMP[TEMP.index("bool TemperatureSensor::resetSensorAssignments"):
                     TEMP.index("bool TemperatureSensor::isConversionInProgress")]
        self.assertNotIn("factoryReset", reset)
        self.assertIn("clearAmbientSensor", reset)
        self.assertIn("clearBeerSensor", reset)

    def test_ui_has_scan_reset_and_detailed_status_fields(self):
        for expected in (
            "temperatureScan", "temperatureReset", "ambientHealth", "beerHealth",
            "currentC", "lastValidC", "measurementAgeMs", "lastConfirmedReachabilityMs",
            "consecutiveReachabilityFailures", "detectedDevices",
            "/api/temperature/scan", "/api/temperature/reset",
        ):
            self.assertIn(expected, PAGE)

    def test_learning_is_conservative_without_address_order_assignment(self):
        self.assertIn("!_health[0].configured && !_health[1].configured && _discoveredCount == 1", TEMP)
        self.assertIn("unknown == 1", TEMP)
        self.assertIn("!_health[0].assignmentError && !_health[1].assignmentError", TEMP)
        self.assertIn("_assignmentsReadable && !_discoveryError", TEMP)


if __name__ == "__main__":
    unittest.main()
