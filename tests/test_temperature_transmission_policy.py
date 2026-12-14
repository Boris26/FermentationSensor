"""Host-side tests for the temperature transmission decision."""

from pathlib import Path
import subprocess
import tempfile
import textwrap
import unittest


ROOT = Path(__file__).parents[1]
COORDINATOR = (ROOT / "src/app/SensorSessionCoordinator.cpp").read_text()
GATEWAY = (ROOT / "src/app/GatewayConnectionManager.cpp").read_text()


class TemperatureTransmissionPolicyTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls._temporary_directory = tempfile.TemporaryDirectory()
        cls.executable = Path(cls._temporary_directory.name) / "policy_test"
        harness = Path(cls._temporary_directory.name) / "policy_test.cpp"
        harness.write_text(textwrap.dedent(
            r"""
            #include "network/TemperatureTransmissionPolicy.h"
            #include <cassert>

            int main()
            {
                TemperatureTransmissionPolicy policy(1.0f);

                // The first valid measurement is eligible.
                assert(policy.shouldSend(20.0f, 18.0f, 1000));
                policy.recordQueuedMeasurement(20.0f, 18.0f, 1000);

                // Changes accumulate against the last queued measurement.
                assert(!policy.shouldSend(20.5f, 18.4f, 61000));
                assert(policy.shouldSend(21.0f, 18.4f, 121000));
                policy.recordQueuedMeasurement(21.0f, 18.4f, 121000);

                // Either temperature can independently trigger a send.
                assert(policy.shouldSend(21.0f, 19.4f, 181000));
                policy.recordQueuedMeasurement(21.0f, 19.4f, 181000);

                // The threshold is inclusive.
                assert(policy.shouldSend(20.0f, 19.4f, 241000));
                assert(!policy.shouldSend(20.1f, 20.3f, 241000));

                // A failed enqueue does not update the reference, so the same
                // relevant change remains eligible on the next cycle.
                assert(policy.shouldSend(22.0f, 19.4f, 241000));
                assert(policy.shouldSend(22.0f, 19.4f, 301000));
                policy.recordQueuedMeasurement(22.0f, 19.4f, 301000);

                // A newly acknowledged transport session requests one snapshot.
                policy.requestCurrentMeasurement();
                assert(policy.isCurrentMeasurementRequested());
                assert(policy.shouldSend(22.0f, 19.4f, 361000));
                policy.clearCurrentMeasurementRequest();
                assert(!policy.isCurrentMeasurementRequested());
                assert(!policy.shouldSend(22.0f, 19.4f, 600999));
                assert(policy.shouldSend(22.0f, 19.4f, 601000));
                assert(policy.shouldSend(22.0f, 19.4f, 661000)); // retry a failed enqueue
                policy.recordQueuedMeasurement(22.0f, 19.4f, 661000);
                assert(!policy.shouldSend(22.0f, 19.4f, 721000));

                // A stopped session cannot suppress the next session's first value.
                policy.resetRuntimeState();
                assert(!policy.isCurrentMeasurementRequested());
                assert(policy.shouldSend(22.1f, 19.5f, 721000));

                // The elapsed duration survives the device clock wrapping.
                policy.recordQueuedMeasurement(22.0f, 19.4f, UINT32_MAX - 1000);
                assert(!policy.shouldSend(22.0f, 19.4f, 298998));
                assert(policy.shouldSend(22.0f, 19.4f, 298999));

                return 0;
            }
            """
        ))
        subprocess.run(
            [
                "g++", "-std=c++11", "-Wall", "-Wextra", "-Werror",
                "-I", str(ROOT / "include"), str(harness),
                str(ROOT / "src/network/TemperatureTransmissionPolicy.cpp"),
                "-o", str(cls.executable),
            ],
            check=True,
        )

    @classmethod
    def tearDownClass(cls):
        cls._temporary_directory.cleanup()

    def test_policy_scenarios(self):
        subprocess.run([str(self.executable)], check=True)

    def test_only_successful_enqueue_updates_policy(self):
        send = COORDINATOR.index("if (_transport.bufferTemperature(")
        record = COORDINATOR.index(
            "_temperaturePolicy.recordQueuedMeasurement(", send
        )
        self.assertLess(send, record)

    def test_registration_ack_edge_requests_current_measurement(self):
        self.assertIn("registered && !_serverWasRegistered", GATEWAY)
        self.assertIn("_temperaturePolicy.requestCurrentMeasurement();", GATEWAY)


if __name__ == "__main__":
    unittest.main()
