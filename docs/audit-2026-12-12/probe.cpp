#include <iostream>
#include "control/TemperatureController.h"
#include "sensors/BubbleActivityAggregator.h"
unsigned long millis() { return 0; }
struct Actuator : IHeatingActuator { void setHeating(bool) override {} };
int main() {
 Actuator a; TemperatureController c(a); auto cfg=SensorConfig::defaults(); cfg.minimumHeatingOffTimeSeconds=0; c.applyConfig(cfg); c.begin();
 TemperatureControlState s; s.targetTemperatureC=20; s.targetTemperatureValid=true; s.controlEnabled=false; s.sequence=10; s.receivedAtMs=100;
 c.setBeerTemperature(18,true,100); c.setControlState(s); c.update(100,false,true);
 std::cout << "sequence=10 disabled: " << c.isHeatingRequested() << '\n';
 s.controlEnabled=true; s.sequence=9; s.receivedAtMs=200; c.setControlState(s); c.update(200,false,true);
 std::cout << "older sequence=9 enabled: " << c.isHeatingRequested() << '\n';
 c.update(300,false,false); std::cout << "disconnected: " << c.isHeatingRequested() << '\n';
 c.update(400,false,true); std::cout << "reconnected without new state: " << c.isHeatingRequested() << '\n';
 BubbleActivityAggregator b(60000); b.start(0); b.recordPressureDelta(3); b.recordBubble(); b.update(120001);
 std::cout << "after missed windows: revision=" << b.completedWindowRevision() << " samples=" << b.completedWindow().pressureSampleCount << " bubbles=" << b.completedWindow().bubbleCount << '\n';
}
