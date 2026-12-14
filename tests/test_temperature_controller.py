from pathlib import Path
import subprocess
import tempfile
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

    def test_shadow_actuator_and_controller_log_state_changes(self):
        harness = r'''
#include "control/SerialHeatingActuator.h"
#include "control/TemperatureController.h"
#include "network/Log.h"
#include <cassert>
#include <string>
#include <vector>

struct Event { LogLevel level; std::string component, message; };
unsigned long clockMs = 0;
unsigned long millis() { return clockMs; }

int main() {
    std::vector<Event> log;
    Log::output().context = &log;
    Log::output().sink = [](void* context, LogLevel level, const char* component, const char* message) {
        static_cast<std::vector<Event>*>(context)->push_back({level, component, message});
    };
    const auto count = [&](LogLevel level, const char* component, const char* message) {
        unsigned hits = 0;
        for (const auto& event : log) {
            if (event.level == level && event.component == component &&
                event.message.find(message) != std::string::npos) ++hits;
        }
        return hits;
    };

    SerialHeatingActuator actuator;
    TemperatureController controller(actuator);
    actuator.begin();
    controller.begin();
    assert(count(LogLevel::INFO, "HeatingActuator", "Heating OFF mode=SHADOW physical_heating=false initial=true") == 1);
    auto config = SensorConfig::defaults();
    config.minimumHeatingOffTimeSeconds = 0;
    controller.applyConfig(config);
    controller.setGatewaySession(1, true);
    TemperatureControlState state;
    state.targetTemperatureC = 20;
    state.targetTemperatureValid = state.controlEnabled = true;
    state.connectionGeneration = 1;
    assert(controller.setControlState(state));
    controller.update(1, false, true);
    assert(count(LogLevel::WARN, "TemperatureController", "reason=beer_temperature_missing") == 1);
    controller.setBeerTemperature(18, true, 2);
    controller.update(2, false, true);
    assert(controller.isHeatingRequested());
    assert(count(LogLevel::INFO, "HeatingActuator", "Heating ON mode=SHADOW physical_heating=false") == 1);
    assert(count(LogLevel::INFO, "TemperatureController", "TARGET_TEMPERATURE_CHANGED target_c=20.00") == 1);
    const auto before = log.size();
    state.sequence++;
    state.receivedAtMs = 3;
    assert(controller.setControlState(state));
    controller.update(3, false, true);
    assert(log.size() == before);

    state.sequence++;
    state.targetTemperatureC = 21;
    assert(controller.setControlState(state));
    assert(count(LogLevel::INFO, "TemperatureController", "TARGET_TEMPERATURE_CHANGED target_c=21.00") == 1);
    controller.update(60004, false, true);
    assert(!controller.isHeatingRequested());
    assert(count(LogLevel::INFO, "HeatingActuator", "Heating OFF mode=SHADOW physical_heating=false") == 2);
    assert(count(LogLevel::WARN, "TemperatureController", "HEATING_SAFETY_INHIBIT reason=control_state_stale") == 1);
    assert(count(LogLevel::INFO, "TemperatureController", "enabled=false reason=control_state_stale") == 1);
    controller.update(60005, false, true);
    assert(count(LogLevel::WARN, "TemperatureController", "reason=control_state_stale") == 1);
    controller.update(60006, false, false);
    assert(count(LogLevel::WARN, "TemperatureController", "reason=gateway_disconnected") == 1);
}
'''
        with tempfile.TemporaryDirectory() as name:
            directory = Path(name)
            (directory / "Arduino.h").write_text("#pragma once\nunsigned long millis();\n")
            (directory / "test.cpp").write_text(harness)
            binary = directory / "test"
            subprocess.run([
                "g++", "-std=c++11", "-Wall", "-Wextra", "-Werror",
                "-I", str(directory), "-I", str(ROOT / "include"), str(directory / "test.cpp"),
                str(ROOT / "src/control/TemperatureController.cpp"),
                str(ROOT / "src/control/SerialHeatingActuator.cpp"),
                str(ROOT / "src/config/SensorConfig.cpp"), "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True)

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
