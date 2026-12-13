"""Behavioural control-state sequencing/session tests with a controlled clock."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
HARNESS = r'''
#include "control/TemperatureController.h"
#include <cassert>
#include <climits>
#include <string>
#include <vector>
unsigned long nowMs = 100;
unsigned long millis() { return nowMs; }
class Actuator : public IHeatingActuator {
public:
    std::vector<bool> writes;
    void setHeating(bool on) override { writes.push_back(on); }
};
TemperatureControlState state(uint32_t sequence, bool enabled, uint32_t generation=1) {
    TemperatureControlState result;
    result.sequence=sequence;
    result.controlEnabled=enabled;
    result.targetTemperatureC=20;
    result.targetTemperatureValid=true;
    result.receivedAtMs=nowMs;
    result.connectionGeneration=generation;
    return result;
}
void check(TemperatureController& controller, bool heating, bool connected=true) {
    controller.update(nowMs,false,connected);
    assert(controller.isHeatingRequested()==heating);
}
int main(int argc,char** argv) {
    assert(argc==2); std::string scenario=argv[1];
    if(scenario=="rollover") nowMs=ULONG_MAX-100;
    Actuator actuator;
    TemperatureController controller(actuator);
    SensorConfig config=SensorConfig::defaults();
    config.minimumHeatingOffTimeSeconds=0;
    config.minimumHeatingOnTimeSeconds=0;
    config.temperatureControlStateMaxAgeMs=200;
    config.temperatureMeasurementMaxAgeMs=10000;
    controller.applyConfig(config);
    controller.begin();
    controller.setGatewaySession(1,true);
    controller.setBeerTemperature(18,true,nowMs);
    if(scenario=="monotone") {
        assert(controller.setControlState(state(10,false))); check(controller,false);
        ++nowMs; assert(!controller.setControlState(state(9,true))); check(controller,false);
        ++nowMs; assert(!controller.setControlState(state(10,true))); check(controller,false);
        ++nowMs; assert(controller.setControlState(state(11,true))); check(controller,true);
    } else if(scenario=="duplicate-expiry" || scenario=="rollover") {
        const unsigned long received=nowMs;
        assert(controller.setControlState(state(10,true))); check(controller,true);
        nowMs=received+150;
        assert(!controller.setControlState(state(10,true))); check(controller,true);
        nowMs=received+200; check(controller,true);
        nowMs=received+201; check(controller,false);
        assert(controller.getSafetyReason()==HeatingSafetyReason::CONTROL_STATE_STALE);
        assert(!controller.setControlState(state(10,true))); check(controller,false);
        assert(controller.setControlState(state(11,true))); check(controller,true);
    } else if(scenario=="disconnect" || scenario=="registration-loss") {
        assert(controller.setControlState(state(10,true))); check(controller,true);
        if(scenario=="registration-loss") {
            controller.setGatewaySession(1,false);
            assert(!controller.isHeatingRequested());
            assert(!controller.setControlState(state(11,true)));
        } else {
            check(controller,false,false);
        }
        ++nowMs;
        // A registered socket without a newly accepted grant must remain OFF.
        controller.setGatewaySession(1,true); check(controller,false);
        assert(!controller.setControlState(state(10,true)));
        assert(controller.setControlState(state(11,true))); check(controller,true);
    } else if(scenario=="generation-change" || scenario=="short-reconnect") {
        auto old=state(10,true);
        assert(controller.setControlState(old)); check(controller,true);
        ++nowMs;
        if(scenario=="short-reconnect") controller.setGatewaySession(1,false);
        // Also catches a reconnect whose down edge the application did not observe.
        controller.setGatewaySession(2,true);
        assert(!controller.isHeatingRequested()); check(controller,false);
        assert(!controller.setControlState(old)); check(controller,false);
        assert(controller.setControlState(state(1,true,2))); check(controller,true);
    } else if(scenario=="same-session") {
        assert(controller.setControlState(state(10,true))); check(controller,true);
        ++nowMs; controller.setGatewaySession(1,true); check(controller,true);
    } else if(scenario=="assignment-reset") {
        assert(controller.setControlState(state(10,true))); check(controller,true);
        controller.clearControlState(); check(controller,false);
        assert(!controller.setControlState(state(10,true))); check(controller,false);
        assert(controller.setControlState(state(11,true))); check(controller,true);
    } else if(scenario=="new-session-sequence") {
        assert(controller.setControlState(state(UINT32_MAX,false))); check(controller,false);
        assert(!controller.setControlState(state(1,true))); check(controller,false);
        controller.setGatewaySession(2,true);
        assert(controller.setControlState(state(1,true,2))); check(controller,true);
    } else if(scenario=="disabled-wins") {
        assert(controller.setControlState(state(9,true))); check(controller,true);
        ++nowMs; assert(controller.setControlState(state(10,false))); check(controller,false);
        ++nowMs; assert(!controller.setControlState(state(9,true))); check(controller,false);
        assert(!controller.setControlState(state(10,true))); check(controller,false);
    } else if(scenario=="explicit-zero") {
        assert(controller.setControlState(state(0,false))); check(controller,false);
        assert(!controller.setControlState(state(0,true))); check(controller,false);
        assert(controller.setControlState(state(1,true))); check(controller,true);
    } else if(scenario=="unregistered-start") {
        controller.setGatewaySession(1,false);
        assert(!controller.setControlState(state(1,true))); check(controller,false,false);
        controller.setGatewaySession(1,true); check(controller,false);
        assert(controller.setControlState(state(1,true))); check(controller,true);
    } else assert(false);
    // All actuator effects are writes to this in-memory shadow double.
    assert(!actuator.writes.empty() && actuator.writes.front()==false);
}
'''


class TemperatureControlSafetyTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory=tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.directory.cleanup)
        directory=Path(cls.directory.name)
        (directory/"Arduino.h").write_text("#pragma once\nunsigned long millis();\n")
        source=directory/"control.cpp"
        source.write_text(HARNESS)
        cls.executable=directory/"control"
        subprocess.run([
            "g++","-std=c++14","-Wall","-Wextra","-Werror","-I",str(directory),
            "-I",str(ROOT/"include"),str(source),
            str(ROOT/"src/control/TemperatureController.cpp"),
            str(ROOT/"src/config/SensorConfig.cpp"),"-o",str(cls.executable),
        ],check=True)

    def run_scenario(self,name):
        subprocess.run([str(self.executable),name],check=True,timeout=5)


def add_scenario(name):
    def test(self): self.run_scenario(name)
    setattr(TemperatureControlSafetyTests,"test_"+name.replace("-","_"),test)


for scenario in (
    "monotone","disabled-wins","duplicate-expiry","disconnect","registration-loss",
    "generation-change","short-reconnect","same-session","assignment-reset",
    "new-session-sequence","rollover","unregistered-start","explicit-zero",
):
    add_scenario(scenario)


if __name__=="__main__": unittest.main()
