"""Static regression checks for the temporary field diagnostics."""
from pathlib import Path
import unittest

ROOT = Path(__file__).parents[1]
APP = (ROOT / "src/app/FermentationSensorApplication.cpp").read_text()
CLIENT = (ROOT / "src/network/ServerClient.cpp").read_text()
NETWORK = (ROOT / "src/network/NetworkManager.cpp").read_text()
TEMPERATURE = (ROOT / "src/sensors/TemperatureSensor.cpp").read_text()
POLICY = (ROOT / "include/network/WifiPolicy.h").read_text()
PRESSURE_DRIVER = (ROOT / "src/sensors/Lwlp5000Driver.cpp").read_text()


class NetworkDisconnectDiagnosticTests(unittest.TestCase):
    def test_disconnect_separates_wifi_and_socket_evidence(self):
        for token in ("reason=", "wifiStatus=", "rssi=", "socketConnected=",
                      "lastRxAge=", "lastTxAge="):
            self.assertIn(token, CLIENT)

    def test_socket_lifecycle_and_wifi_edges_are_logged(self):
        for token in ("WS_CONNECT_ATTEMPT", "WS_CONNECTED", "WS_DISCONNECTED",
                      "WS_RECONNECT_SCHEDULED", "WS_TX", "WS_RX"):
            self.assertIn(token, CLIENT)
        self.assertIn("WIFI_DISCONNECTED sequence=", NETWORK)
        self.assertIn("WIFI_CONNECTED", NETWORK)

    def test_wifi_rssi_is_logged_periodically(self):
        self.assertIn("RssiLogMs=30000", POLICY)
        self.assertIn("WIFI_RSSI rssi=", NETWORK)

    def test_failed_wifi_connect_logs_native_status(self):
        for token in ("WIFI_CONNECT_FAILED", "WIFI_CONNECT generation=", "fallback=",
                      "WIFI_API operation=", "result=", "reason="):
            self.assertIn(token, NETWORK)

    def test_connected_wifi_diagnostics_identify_access_point_without_manual_scan(self):
        for token in ("target_bssid=", "actual_bssid=", "channel=", "esp_wifi_sta_get_ap_info"):
            self.assertIn(token, NETWORK)
        self.assertNotIn("scanNetworks()", NETWORK)

    def test_connection_prefers_strongest_matching_access_point(self):
        self.assertIn("WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);", NETWORK)
        self.assertIn("WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);", NETWORK)
        self.assertIn("ap.rssi>best.rssi", NETWORK)

    def test_slow_loop_log_has_requested_thresholds_and_components(self):
        for token in ("loopDuration > 100", "loopDuration > 500",
                      "loopDuration > 1000", "NetworkManager.update",
                      "SensorSessionCoordinator.updateMeasurements", "PressureSensor.update",
                      "RemoteLogger.update/WiFi notification", "TemperatureController.update",
                      "Heating RemoteLogger"):
            self.assertIn(token, APP)

    def test_moderate_slow_loop_logging_is_rate_limited(self):
        self.assertIn("SLOW_LOOP_DETAIL_LOG_INTERVAL_MS = 60000", APP)
        self.assertIn("severeSlowLoop = loopDuration > 500", APP)
        self.assertIn("lastModerateSlowLoopLogMs == 0", APP)
        self.assertIn("severeSlowLoop || moderateSlowLoopDue", APP)

    def test_temperature_conversion_is_async_but_pressure_wait_is_known(self):
        self.assertIn("CONVERSION_MS = 750", TEMPERATURE)
        self.assertIn("now - _conversionStartedMs", TEMPERATURE)
        self.assertNotIn("delay(", TEMPERATURE)
        self.assertIn("delay(CONVERSION_TIME_MS)", PRESSURE_DRIVER)


if __name__ == "__main__":
    unittest.main()
