"""Host-side tests for the fixed generic measurement ring buffer."""

from pathlib import Path
import subprocess
import tempfile
import textwrap
import unittest


ROOT = Path(__file__).parents[1]
HEADER = (ROOT / "include/network/MeasurementOutbox.h").read_text()
SOURCE = (ROOT / "src/network/MeasurementOutbox.cpp").read_text()
MAIN = (ROOT / "src/app/MeasurementTransport.cpp").read_text()
COORDINATOR = (ROOT / "src/app/SensorSessionCoordinator.cpp").read_text()
APPLICATION = (ROOT / "src/app/FermentationSensorApplication.cpp").read_text()
CLIENT = (ROOT / "src/network/ServerClient.cpp").read_text()


class MeasurementOutboxTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary_directory = tempfile.TemporaryDirectory()
        cls.executable = Path(cls.temporary_directory.name) / "outbox_test"
        harness = Path(cls.temporary_directory.name) / "outbox_test.cpp"
        harness.write_text(textwrap.dedent(r"""
            #include "network/MeasurementOutbox.h"
            #include <cassert>
            #include <stdint.h>

            class FakeSequenceSource : public MeasurementSequenceSource
            {
            public:
                explicit FakeSequenceSource(uint32_t first) : nextValue(first) {}
                bool next(uint32_t& sequence) override
                {
                    ++calls;
                    if (fail) return false;
                    sequence = nextValue++;
                    return true;
                }
                uint32_t nextValue;
                uint32_t calls = 0;
                bool fail = false;
            };

            int main()
            {
                FakeSequenceSource sequences(100);
                MeasurementOutbox outbox(5000, sequences);
                assert(outbox.empty());
                assert(outbox.capacity() == MEASUREMENT_OUTBOX_CAPACITY);

                assert(outbox.enqueueTemperature(20.0f, 18.0f, true, 0.08f, 1000));
                BubbleActivityWindow zeroWindow;
                zeroWindow.durationMs = 60000;
                zeroWindow.completedAtMs = 61000;
                zeroWindow.bubbleCount = 0;
                zeroWindow.averagePressureDeltaPa = -1.25f;
                zeroWindow.pressureSampleCount = 600;
                assert(outbox.enqueueBubbleActivity(zeroWindow));

                assert(outbox.size() == 2);
                assert(outbox.front().type == MeasurementType::TEMPERATURE);
                assert(outbox.front().sequence == 100);
                assert(outbox.front().payload.temperature.beerTemperature == 20.0f);
                assert(outbox.front().payload.temperature.ambientTemperature == 18.0f);
                assert(outbox.front().payload.temperature.pressureAvailable);
                assert(outbox.front().payload.temperature.pressurePa == 0.08f);
                assert(outbox.front().ageSeconds(121000) == 120);
                assert(outbox.back().sequence == 101);

                // Local send success retains the immutable front until ACK.
                assert(!outbox.shouldSend(false, false, 100));
                assert(!outbox.shouldSend(true, false, 100));
                assert(outbox.shouldSend(true, true, 100));
                outbox.recordSuccessfulSend(100);
                assert(outbox.front().sequence == 100);
                assert(!outbox.shouldSend(true, true, 5099));
                assert(outbox.shouldSend(true, true, 5100));
                assert(outbox.front().ageSeconds(181000) == 180);
                assert(!outbox.acknowledge(999));
                assert(outbox.acknowledge(100));

                // Mixed types use one sequence namespace and preserve FIFO.
                assert(outbox.front().type == MeasurementType::BUBBLE_ACTIVITY);
                assert(outbox.front().sequence == 101);
                assert(outbox.front().payload.bubbleActivity.bubbleCount == 0);
                assert(outbox.front().payload.bubbleActivity.windowSeconds == 60);
                assert(outbox.front().payload.bubbleActivity.averagePressureDeltaPa == -1.25f);
                assert(outbox.front().ageSeconds(186000) == 125);
                assert(outbox.shouldSend(true, true, 5101));
                outbox.recordSuccessfulSend(5101);
                assert(outbox.front().payload.bubbleActivity.averagePressureDeltaPa == -1.25f);
                outbox.onTransportUnavailable();
                assert(outbox.front().sequence == 101);
                assert(outbox.shouldSend(true, true, 5102));
                assert(outbox.acknowledge(101));

                // ACK and retry do not allocate; a new temperature does.
                assert(sequences.calls == 2);
                assert(outbox.enqueueTemperature(21.0f, 19.0f, false, 0, 70000));
                assert(outbox.front().sequence == 102);
                assert(sequences.calls == 3);
                outbox.recordSuccessfulSend(5200);
                assert(outbox.shouldSend(true, true, 10200));
                assert(sequences.calls == 3);
                assert(outbox.acknowledge(102));
                assert(sequences.calls == 3);

                // Fill the configured ring and verify DROP OLDEST overflow.
                for (size_t i = 0; i < outbox.capacity(); ++i) {
                    assert(outbox.enqueueTemperature(i, i, false, 0, i));
                }
                assert(outbox.full());
                const uint32_t droppedSequence = outbox.front().sequence;
                assert(outbox.enqueueBubbleActivity(zeroWindow));
                assert(outbox.full());
                assert(outbox.droppedCount() == 1);
                assert(outbox.lastDroppedType() == MeasurementType::TEMPERATURE);
                assert(outbox.lastDroppedSequence() == droppedSequence);
                assert(!outbox.acknowledge(droppedSequence));
                assert(outbox.front().sequence == droppedSequence + 1);
                assert(outbox.back().type == MeasurementType::BUBBLE_ACTIVITY);
                assert(outbox.back().payload.bubbleActivity.averagePressureDeltaPa == -1.25f);

                BubbleActivityWindow missingPressure;
                missingPressure.durationMs = 60000;
                assert(!outbox.enqueueBubbleActivity(missingPressure));
                const uint32_t sequenceCallsBeforeInvalidWindows = sequences.calls;
                BubbleActivityWindow invalidDuration = zeroWindow;
                invalidDuration.durationMs = 999;
                assert(!outbox.enqueueBubbleActivity(invalidDuration));
                invalidDuration.durationMs = 1500;
                assert(!outbox.enqueueBubbleActivity(invalidDuration));
                assert(sequences.calls == sequenceCallsBeforeInvalidWindows);

                // Allocation fails closed without dropping or appending data.
                const size_t sizeBeforeFailure = outbox.size();
                const uint32_t frontBeforeFailure = outbox.front().sequence;
                sequences.fail = true;
                assert(!outbox.enqueueTemperature(1, 2, false, 0, 3));
                assert(outbox.size() == sizeBeforeFailure);
                assert(outbox.front().sequence == frontBeforeFailure);

                // STOP discards runtime data without rewinding the allocator.
                sequences.fail = false;
                outbox.resetRuntimeState();
                assert(outbox.empty());
                assert(outbox.size() == 0);
                assert(outbox.enqueueTemperature(22, 20, false, 0, 4));
                assert(outbox.front().sequence == sequences.nextValue - 1);
                assert(outbox.front().sequence > frontBeforeFailure);

                // Unsigned subtraction naturally handles millis() rollover.
                OutboxEntry wrapped = {};
                wrapped.capturedAtMs = UINT32_MAX - 999;
                assert(wrapped.ageSeconds(1000) == 2);

                assert(sizeof(OutboxEntry) == 32);
                return 0;
            }
        """))
        subprocess.run([
            "g++", "-std=c++11", "-Wall", "-Wextra", "-Werror",
            "-I", str(ROOT / "include"), str(harness),
            str(ROOT / "src/network/MeasurementOutbox.cpp"), "-o", str(cls.executable),
        ], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.temporary_directory.cleanup()

    def test_fifo_ack_retry_age_and_overflow(self):
        subprocess.run([str(self.executable)], check=True)

    def test_no_dynamic_queue_or_non_measurement_payload(self):
        sources = HEADER + SOURCE
        for token in ("std::vector", "std::deque", "std::queue", "new ", "malloc"):
            self.assertNotIn(token, sources)
        for token in ("BubbleEvent", "baseline", "noise", "trigger", "REGISTER_SENSOR"):
            self.assertNotIn(token, sources)

    def test_main_transfers_ownership_only_after_enqueue(self):
        enqueue = MAIN.index("_outbox.enqueueBubbleActivity(")
        acknowledge = MAIN.index("acknowledgeCompletedBubbleActivityWindow();", enqueue)
        self.assertLess(enqueue, acknowledge)
        self.assertIn("_outbox.enqueueTemperature(", MAIN)
        self.assertIn("_session.isRunning()", COORDINATOR)
        self.assertIn("_measurementTransport.update(_measurementSequenceReady);", APPLICATION)
        transport = MAIN[MAIN.index("void MeasurementTransport::update("):]
        self.assertNotIn("_session.isRunning()", transport)
        for diagnostic in (
            "MEASUREMENT_BUFFERED,", "MEASUREMENT_SENT,", "MEASUREMENT_RETRY,",
            "MEASUREMENT_ACK,", "MEASUREMENT_OUTBOX_OVERFLOW,",
        ):
            self.assertIn(diagnostic, MAIN)

    def test_wire_protocol_and_dynamic_age(self):
        sender = CLIENT[CLIENT.index("bool ServerClient::sendMeasurement("):]
        for field in (
            "TEMPERATURE_MEASUREMENT", "BUBBLE_ACTIVITY", "sequence",
            "measurementAgeSeconds", "windowEndAgeSeconds",
            "averagePressureDeltaPa",
        ):
            self.assertIn(field, sender)
        self.assertIn("measurement.ageSeconds(nowMs)", sender)
        self.assertNotIn("BUBBLE_ACTIVITY_ACK", CLIENT)
        self.assertIn('type.stringEquals("MEASUREMENT_ACK")', CLIENT)
        self.assertIn('root.member("sequence").unsignedInteger(sequence)', CLIENT)

    def test_largest_expected_json_fits_websocket_buffer(self):
        device_id = "x" * 36
        temperature = (
            '{"type":"TEMPERATURE_MEASUREMENT","deviceId":"' + device_id +
            '","sequence":4294967295,"beerTemperature":-127.0,'
            '"ambientTemperature":-127.0,"pressurePa":-500.00,'
            '"measurementAgeSeconds":4294967}'
        )
        bubble = (
            '{"type":"BUBBLE_ACTIVITY","deviceId":"' + device_id +
            '","sequence":4294967295,"bubbleCount":65535,'
            '"windowSeconds":4294967,"averagePressureDeltaPa":-500.00,'
            '"windowEndAgeSeconds":4294967}'
        )
        self.assertLessEqual(len(temperature), 256)
        self.assertLessEqual(len(bubble), 256)


if __name__ == "__main__":
    unittest.main()
