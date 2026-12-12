from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]


class TemperatureControllerTests(unittest.TestCase):
    def test_shadow_controller_contract_exists(self):
        header = (ROOT / "include/control/TemperatureController.h").read_text()
        source = (ROOT / "src/control/TemperatureController.cpp").read_text()
        self.assertIn("IHeatingActuator&", header)
        self.assertIn("applyHeating(false", source)
        self.assertIn("_beerTemperatureC >= target", source)
        self.assertIn("temperatureControlStateMaxAgeMs", source)
        self.assertIn("temperatureMeasurementMaxAgeMs", source)

    def test_serial_actuator_emits_only_state_changes(self):
        source = (ROOT / "src/control/SerialHeatingActuator.cpp").read_text()
        self.assertIn("[Heating][SHADOW]", source)
        self.assertIn("Heizung EIN", source)
        self.assertIn("Heizung AUS", source)
        self.assertIn("if (_initialized && _heating == enabled) return", source)

    def test_control_state_is_received_over_existing_websocket(self):
        server = (ROOT / "src/network/ServerClient.cpp").read_text()
        app = (ROOT / "src/app/FermentationSensorApplication.cpp").read_text()
        self.assertIn("TEMPERATURE_CONTROL_STATE", server)
        self.assertIn("targetTemperature", server)
        self.assertIn("controlEnabled", server)
        self.assertIn("takeTemperatureControlState", app)

    def test_config_defaults_and_validation(self):
        config = (ROOT / "include/config/SensorConfig.h").read_text()
        source = (ROOT / "src/config/SensorConfig.cpp").read_text()
        for field in (
            "temperatureHysteresisC", "minimumHeatingOnTimeSeconds",
            "minimumHeatingOffTimeSeconds", "temperatureMeasurementMaxAgeMs",
            "temperatureControlStateMaxAgeMs",
        ):
            self.assertIn(field, config)
            self.assertIn(field, source)


if __name__ == "__main__":
    unittest.main()
