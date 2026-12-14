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

    const auto controllerEvents = [&](LogLevel level, const char* message) {
        return count(level, "TemperatureController", message);
    };
    const auto actuatorEvents = [&](const char* message) {
        return count(LogLevel::INFO, "HeatingActuator", message);
    };

    SerialHeatingActuator actuator;
    TemperatureController controller(actuator);
    actuator.begin();
    actuator.begin();
    controller.begin();
    assert(actuatorEvents("[SHADOW] Heating OFF physical_heating=false initial=true") == 1);
    auto config = SensorConfig::defaults();
    config.minimumHeatingOffTimeSeconds = 0;
    controller.applyConfig(config);
    controller.setGatewaySession(1, true);
    TemperatureControlState state;
    state.targetTemperatureC = 40;
    state.targetTemperatureValid = state.controlEnabled = true;
    state.connectionGeneration = 1;
    state.sequence = 10;
    state.receivedAtMs = 1;
    assert(controller.setControlState(state));
    assert(controllerEvents(LogLevel::INFO, "Temperature control enabled") == 1);
    assert(controllerEvents(LogLevel::INFO, "Target temperature changed, current=unavailable, target=40.0°C") == 1);
    controller.update(1, true, true);
    assert(controllerEvents(LogLevel::INFO, "heating_requested=OFF, control_enabled=true, sequence=10, reason=MEASUREMENT_INACTIVE") == 1);
    controller.update(1, false, true);
    assert(controllerEvents(LogLevel::WARN, "reason=NO_TEMPERATURE") == 1);
    clockMs = 2;
    controller.setBeerTemperature(21.5, true, 2);
    controller.update(2, false, true);
    assert(controller.isHeatingRequested());
    assert(actuatorEvents("[SHADOW] Heating ON physical_heating=false initial=false") == 1);
    assert(controllerEvents(LogLevel::INFO, "Heating requested: ON, current=21.5°C, target=40.0°C, heating_requested=ON, control_enabled=true") == 1);
    const auto before = log.size();
    assert(!controller.setControlState(state));
    state.sequence++;
    state.receivedAtMs = 3;
    assert(controller.setControlState(state));
    clockMs = 3;
    controller.setBeerTemperature(21.6, true, 3);
    controller.update(3, false, true);
    assert(log.size() == before);

    state.sequence++;
    state.targetTemperatureC = 41;
    assert(controller.setControlState(state));
    assert(controllerEvents(LogLevel::INFO, "Target temperature changed, current=21.6°C, target=41.0°C") == 1);
    controller.update(60004, false, true);
    assert(!controller.isHeatingRequested());
    assert(actuatorEvents("[SHADOW] Heating OFF") == 2);
    assert(controllerEvents(LogLevel::WARN, "reason=CONTROL_STATE_EXPIRED") == 1);
    assert(controllerEvents(LogLevel::INFO, "Heating requested: OFF, current=21.6°C, target=41.0°C, heating_requested=OFF, control_enabled=true, sequence=12, reason=CONTROL_STATE_EXPIRED") == 1);
    const auto afterExpiry = log.size();
    controller.update(60005, false, true);
    assert(log.size() == afterExpiry);

    state.sequence++;
    state.receivedAtMs = 60006;
    state.controlEnabled = false;
    assert(controller.setControlState(state));
    controller.update(60006, false, true);
    assert(controllerEvents(LogLevel::INFO, "Temperature control disabled") == 1);
    assert(controllerEvents(LogLevel::INFO, "control_enabled=false, sequence=13, reason=CONTROL_DISABLED") == 2);

    state.sequence++;
    state.controlEnabled = true;
    state.targetTemperatureC = 101;
    assert(controller.setControlState(state));
    controller.update(60007, false, true);
    assert(controllerEvents(LogLevel::WARN, "reason=INVALID_TARGET") == 1);
    state.sequence++;
    state.targetTemperatureC = 40;
    state.receivedAtMs = 180004;
    assert(controller.setControlState(state));
    controller.update(180004, false, true);
    assert(controllerEvents(LogLevel::WARN, "reason=BEER_MEASUREMENT_STALE") == 1);

    controller.setBeerTemperature(0, false, 180005);
    controller.update(180005, false, true);
    assert(controllerEvents(LogLevel::WARN, "reason=BEER_MEASUREMENT_INVALID") == 1);
    clockMs = 180006;
    controller.setBeerTemperature(40, true, 180006);
    controller.update(180006, false, true);
    assert(controllerEvents(LogLevel::INFO, "reason=TARGET_REACHED") == 1);
    assert(actuatorEvents("[SHADOW] Heating ON") == 1);
    assert(actuatorEvents("[SHADOW] Heating OFF") == 2);
    controller.update(180007, false, false);
    assert(controllerEvents(LogLevel::WARN, "reason=GATEWAY_DISCONNECTED") == 1);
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
