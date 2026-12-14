"""Execute aggregator -> transport -> real outbox delivery under backpressure."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
STUBS = {
    "Arduino.h": r'''
#pragma once
#include <sstream>
#include <string>
class String {
    std::string value;
public:
    String()=default; String(const char* s):value(s) {}
    bool isEmpty() const { return value.empty(); }
    const char* c_str() const { return value.c_str(); }
    bool operator==(const String& s) const { return value==s.value; }
};
inline unsigned long millis() { return 100000; }
struct SerialOutput {
    std::ostringstream text;
    template<class T> void print(const T& value) { text << value; }
    template<class T> void println(const T& value) { text << value << '\n'; }
};
extern SerialOutput Serial;
''',
    "network/ServerClient.h": r'''
#pragma once
#include "Arduino.h"
#include "network/Log.h"
#include "network/MeasurementOutbox.h"
class ServerClient {
public:
    bool _measurementProtocolV2=false;
    String _assignmentId;
    bool measurementProtocolV2() const { return _measurementProtocolV2; }
    const String& assignmentId() const { return _assignmentId; }
    bool takeMeasurementRejection(uint32_t&,String&,String&) { return false; }
    void recordMeasurementRejection(uint32_t,const String&) {}
    bool connected = false;
    bool registered = false;
    bool ackPending = false;
    uint32_t ack = 0;
    bool takeMeasurementAcknowledgement(uint32_t& result,String* = nullptr) {
        if (!ackPending) return false;
        result = ack; ackPending = false; return true;
    }
    bool isConnected() const { return connected; }
    bool isRegistered() const { return registered; }
    void sendTemperatureRequestError(const String&, const char*) {}
    bool sendMeasurement(const OutboxEntry&, uint32_t, const String& = String()) { return true; }
};
''',
    "sensors/PressureSensor.h": r'''
#pragma once
#include "sensors/BubbleActivityAggregator.h"
class PressureSensor {
public:
    BubbleActivityAggregator windows{1000};
    bool hasCompletedBubbleActivityWindow() const { return windows.hasCompletedWindow(); }
    const BubbleActivityWindow& completedBubbleActivityWindow() const { return windows.completedWindow(); }
    void acknowledgeCompletedBubbleActivityWindow() { windows.acknowledgeCompletedWindow(); }
    uint32_t droppedBubbleActivityWindowCount() const { return windows.droppedWindowCount(); }
    uint32_t unobservedBubbleActivityWindowCount() const { return windows.unobservedWindowCount(); }
    float getPressurePa() const { return 0; }
    bool hasFreshMeasurement(unsigned long) const { return false; }
    unsigned long lastSuccessfulMeasurementMs() const { return 0; }
    unsigned long measurementMaxAgeMs() const { return 300; }
};
''',
}

HARNESS = r'''
#include "app/MeasurementTransport.h"
#include "network/ServerClient.h"
#include "sensors/PressureSensor.h"
#include <cassert>
#include <climits>
#include <string>
SerialOutput Serial;
class Sequences : public MeasurementSequenceSource {
public:
    bool fail = false;
    uint32_t calls = 0;
    uint32_t nextValue = 1;
    bool next(uint32_t& result) override {
        ++calls;
        if (fail) return false;
        result = nextValue++; return true;
    }
};
void observed(BubbleActivityAggregator& windows, unsigned long end, bool bubble = true) {
    windows.recordPressureDelta(2.0f);
    if (bubble) windows.recordBubble();
    windows.update(end);
}
void checkFront(const BubbleActivityAggregator& windows, unsigned long end, unsigned bubbles) {
    assert(windows.hasCompletedWindow());
    const auto& front = windows.completedWindow();
    assert(front.completedAtMs == end);
    assert(front.bubbleCount == bubbles);
    assert(front.pressureSampleCount == 1);
    assert(front.averagePressureDeltaPa == 2.0f);
}
int main(int argc, char** argv) {
    Log::output().sink = [](void*, LogLevel, const char*, const char* message) { Serial.println(message); };
    assert(argc == 2);
    std::string scenario = argv[1];
    PressureSensor sensor;
    auto& windows = sensor.windows;
    windows.start(0);
    Sequences sequences;
    MeasurementOutbox outbox(5000, sequences);
    ServerClient server;
    MeasurementTransport transport(server, outbox, sensor, sequences);
    if (scenario == "skipped-boundaries") {
        observed(windows, 5000);
        checkFront(windows, 1000, 1);
        assert(windows.unobservedWindowCount() == 4);
        observed(windows, 6000, false);
        transport.update(true);
        assert(!windows.hasCompletedWindow());
        assert(outbox.size() == 2);
        assert(outbox.front().capturedAtMs == 1000);
        assert(outbox.front().payload.bubbleActivity.bubbleCount == 1);
        assert(outbox.acknowledge(outbox.front().sequence));
        assert(outbox.front().capturedAtMs == 6000);
        assert(outbox.front().payload.bubbleActivity.bubbleCount == 0);
    } else if (scenario == "fifo") {
        observed(windows, 1000);
        auto revision = windows.completedWindowRevision();
        const auto* head = &windows.completedWindow();
        observed(windows, 2000, false);
        observed(windows, 3000);
        assert(&windows.completedWindow() == head);
        assert(windows.completedWindowRevision() == revision);
        checkFront(windows, 1000, 1);
        transport.update(true);
        for (unsigned i = 1; i <= 3; ++i) {
            assert(outbox.front().capturedAtMs == i * 1000);
            assert(outbox.front().sequence == i);
            assert(outbox.acknowledge(i));
        }
        assert(outbox.empty() && !windows.hasCompletedWindow());
    } else if (scenario == "unobserved") {
        windows.recordBubble(); // no pressure evidence: never fabricate an average
        windows.update(4000);
        assert(!windows.hasCompletedWindow());
        assert(windows.unobservedWindowCount() == 4);
        transport.update(true);
        assert(outbox.empty() && sequences.calls == 0);
        assert(Serial.text.str().find("BUBBLE_WINDOW_UNOBSERVED,4\n") != std::string::npos);
        auto diagnostics = Serial.text.str();
        transport.update(true);
        assert(Serial.text.str() == diagnostics);
        observed(windows, 5000, false);
        transport.update(true);
        assert(outbox.front().payload.bubbleActivity.bubbleCount == 0);
        assert(outbox.front().payload.bubbleActivity.averagePressureDeltaPa == 2.0f);
    } else if (scenario == "pause-resume") {
        observed(windows, 1000);
        windows.recordPressureDelta(2);
        windows.recordBubble();
        windows.pause(1500);
        windows.recordPressureDelta(100);
        windows.recordBubble();
        windows.update(100000);
        windows.resume(100000);
        windows.update(100499);
        checkFront(windows, 1000, 1);
        windows.acknowledgeCompletedWindow();
        assert(!windows.hasCompletedWindow());
        windows.update(100500);
        checkFront(windows, 100500, 1);
        assert(windows.completedWindow().startedAtMs == 1000);
        assert(windows.completedWindow().durationMs == 1000);
        assert(windows.unobservedWindowCount() == 0);
    } else if (scenario == "aggregator-full") {
        const unsigned capacity = BubbleActivityAggregator::COMPLETED_WINDOW_CAPACITY;
        for (unsigned i = 1; i <= capacity + 3; ++i) observed(windows, i * 1000);
        assert(windows.droppedWindowCount() == 3);
        checkFront(windows, 1000, 1);
        windows.update((capacity + 5) * 1000);
        assert(windows.droppedWindowCount() == 3);
        assert(windows.unobservedWindowCount() == 2);
        windows.acknowledgeCompletedWindow();
        observed(windows, (capacity + 6) * 1000, false); // wrap the FIFO tail
        transport.update(true);
        assert(outbox.size() == capacity);
        assert(Serial.text.str().find("BUBBLE_WINDOW_OVERFLOW,3\n") != std::string::npos);
        for (unsigned i = 2; i <= capacity; ++i) {
            assert(outbox.front().capturedAtMs == i * 1000);
            assert(outbox.acknowledge(outbox.front().sequence));
        }
        assert(outbox.front().capturedAtMs == (capacity + 6) * 1000);
        assert(outbox.front().payload.bubbleActivity.bubbleCount == 0);
    } else if (scenario == "outbox-full") {
        for (size_t i = 0; i < outbox.capacity(); ++i)
            assert(outbox.enqueueTemperature(20, 20, false, 0, i));
        const auto originalHead = outbox.front().sequence;
        const auto callsBefore = sequences.calls;
        observed(windows, 1000);
        observed(windows, 2000);
        transport.update(true);
        assert(outbox.full() && outbox.droppedCount() == 0);
        assert(outbox.front().sequence == originalHead);
        assert(sequences.calls == callsBefore);
        checkFront(windows, 1000, 1);
        server.ack = originalHead; server.ackPending = true;
        transport.update(true); // ACK frees precisely one slot
        assert(outbox.full() && outbox.droppedCount() == 0);
        assert(outbox.back().capturedAtMs == 1000);
        checkFront(windows, 2000, 1);
        assert(outbox.acknowledge(outbox.front().sequence));
        transport.update(true);
        assert(outbox.back().capturedAtMs == 2000);
        assert(!windows.hasCompletedWindow());
    } else if (scenario == "sequence-unavailable") {
        observed(windows, 1000);
        observed(windows, 2000);
        transport.update(false);
        assert(sequences.calls == 0 && outbox.empty());
        sequences.fail = true;
        transport.update(true);
        assert(sequences.calls == 1 && outbox.empty());
        checkFront(windows, 1000, 1);
        sequences.fail = false;
        transport.update(true);
        assert(outbox.size() == 2 && !windows.hasCompletedWindow());
    } else if (scenario == "rollover") {
        windows.reconfigure(100);
        windows.start(ULONG_MAX - 149);
        observed(windows, 50);
        checkFront(windows, ULONG_MAX - 49, 1);
        assert(windows.unobservedWindowCount() == 1);
        windows.acknowledgeCompletedWindow();
        observed(windows, 150, false);
        checkFront(windows, 150, 0);
        assert(windows.completedWindow().startedAtMs == 50);
    } else if (scenario == "long-gap") {
        windows.reconfigure(1);
        windows.start(0);
        observed(windows, ULONG_MAX);
        checkFront(windows, 1, 1);
        assert(windows.unobservedWindowCount() ==
            (ULONG_MAX - 1 > UINT32_MAX ? UINT32_MAX : ULONG_MAX - 1));
        windows.update(100);
        assert(windows.unobservedWindowCount() == UINT32_MAX);
        assert(windows.droppedWindowCount() == 0);
    } else if (scenario == "reset") {
        for (unsigned i = 1; i <= 10; ++i) observed(windows, i * 1000);
        windows.update(12000);
        windows.reset();
        transport.resetRuntimeState();
        assert(!windows.hasCompletedWindow() && !windows.isActive());
        assert(windows.droppedWindowCount() == 0 && windows.unobservedWindowCount() == 0);
        windows.start(15000);
        observed(windows, 16000, false);
        checkFront(windows, 16000, 0);
        windows.reconfigure(500);
        assert(!windows.hasCompletedWindow());
        windows.start(17000);
        observed(windows, 17500);
        checkFront(windows, 17500, 1);
    } else assert(false);
}
'''


class BubbleWindowDeliveryTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.directory.cleanup)
        directory = Path(cls.directory.name)
        for name, content in STUBS.items():
            path = directory / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content)
        harness = directory / "delivery.cpp"
        harness.write_text(HARNESS)
        cls.executable = directory / "delivery"
        subprocess.run([
            "g++", "-std=c++11", "-Wall", "-Wextra", "-Werror", "-I", str(directory),
            "-I", str(ROOT / "include"), str(harness),
            str(ROOT / "src/sensors/BubbleActivityAggregator.cpp"),
            str(ROOT / "src/app/MeasurementTransport.cpp"),
            str(ROOT / "src/network/MeasurementOutbox.cpp"),
            "-o", str(cls.executable),
        ], check=True)

    def run_scenario(self, name):
        subprocess.run([str(self.executable), name], check=True, timeout=5)


def add_scenario(name):
    def test(self):
        self.run_scenario(name)
    setattr(BubbleWindowDeliveryTests, "test_" + name.replace("-", "_"), test)


for scenario in (
    "skipped-boundaries", "fifo", "unobserved", "pause-resume", "aggregator-full",
    "outbox-full", "sequence-unavailable", "rollover", "long-gap", "reset",
):
    add_scenario(scenario)


if __name__ == "__main__":
    unittest.main()
