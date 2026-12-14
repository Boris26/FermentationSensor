"""Host-side tests for the controlled SEN0343/LWLP5000 driver."""

from pathlib import Path
import subprocess
import tempfile
import textwrap
import unittest


ROOT = Path(__file__).parents[1]
HEADER = (ROOT / "include/sensors/Lwlp5000Driver.h").read_text()
SOURCE = (ROOT / "src/sensors/Lwlp5000Driver.cpp").read_text()
PLATFORMIO = (ROOT / "platformio.ini").read_text()


class Lwlp5000DriverTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls._temporary_directory = tempfile.TemporaryDirectory()
        temporary = Path(cls._temporary_directory.name)
        (temporary / "Arduino.h").write_text(textwrap.dedent(r"""
            #pragma once
            #include <stdint.h>
            extern unsigned long testMillis;
            inline unsigned long millis() { return testMillis; }
            inline void delay(unsigned long) {}
            struct TestSerial {
                template<typename T> void print(const T&) {}
                template<typename T> void println(const T&) {}
                void print(float, int) {}
                void println(float, int) {}
            };
            extern TestSerial Serial;
        """))
        (temporary / "Wire.h").write_text(textwrap.dedent(r"""
            #pragma once
            #include <stddef.h>
            #include <stdint.h>
            #include <vector>

            class TwoWire {
            public:
                void begin() { began = true; ++beginCount; }
                void beginTransmission(uint8_t address) { lastAddress = address; tx.clear(); }
                size_t write(const uint8_t* data, size_t size) {
                    if (failWrite) return 0;
                    tx.assign(data, data + size);
                    return size;
                }
                uint8_t endTransmission() { return failTransmission ? 4 : 0; }
                uint8_t requestFrom(uint8_t address, uint8_t count) {
                    lastAddress = address;
                    readIndex = 0;
                    return shortRead ? count - 1 : static_cast<uint8_t>(response.size());
                }
                int available() { return static_cast<int>(response.size() - readIndex); }
                int read() { return response.at(readIndex++); }

                bool began = false;
                int beginCount = 0;
                bool failWrite = false;
                bool failTransmission = false;
                bool shortRead = false;
                uint8_t lastAddress = 0xff;
                size_t readIndex = 0;
                std::vector<uint8_t> tx;
                std::vector<uint8_t> response;
            };

            extern TwoWire Wire;
        """))
        harness = temporary / "lwlp5000_driver_test.cpp"
        harness.write_text(textwrap.dedent(r"""
            #include "sensors/Lwlp5000Driver.h"
            #include "sensors/PressureSensor.h"
            #include <Arduino.h>
            #include <Wire.h>
            #include <cassert>
            #include <cmath>

            TwoWire Wire;
            TestSerial Serial;
            unsigned long testMillis = 0;

            bool closeTo(float actual, float expected, float tolerance = 0.07f)
            {
                return std::fabs(actual - expected) <= tolerance;
            }

            std::vector<uint8_t> responseFor(
                uint16_t pressureRaw,
                uint8_t status = 0,
                uint16_t temperatureRaw = 32768
            )
            {
                const uint16_t encodedPressure = pressureRaw << 2;
                return {status,
                    static_cast<uint8_t>(encodedPressure >> 8),
                    static_cast<uint8_t>(encodedPressure), 0,
                    static_cast<uint8_t>(temperatureRaw >> 8),
                    static_cast<uint8_t>(temperatureRaw), 0};
            }

            void runtimeLifecycle()
            {
                SensorConfig config = SensorConfig::defaults();
                config.calibrationMs = 1000;
                config.bubbleActivityWindowMs = 1000;
                PressureSensor pressure;
                pressure.applyConfig(config);
                Wire.failTransmission = true;
                pressure.begin();
                assert(!pressure.isAvailable());
                pressure.onSessionRunning();
                testMillis = 4999;
                pressure.recoverInitialization();
                assert(Wire.beginCount == 1);
                assert(!pressure.hasFreshMeasurement(testMillis));

                testMillis = 5000;
                Wire.failTransmission = false;
                Wire.shortRead = true;
                pressure.recoverInitialization();
                assert(Wire.beginCount == 2 && pressure.isAvailable());
                pressure.update();
                assert(!pressure.isLastReadValid() && pressure.hasReadAttempted());

                testMillis = 6000;
                Wire.shortRead = false;
                Wire.response = responseFor(8192);
                pressure.update(); // first valid sample is also the first calibration sample
                assert(pressure.hasFreshMeasurement(testMillis) && pressure.getPressurePa() == 0.0f);
                assert(!pressure.hasFreshMeasurement(6301));
                testMillis = 6200;
                pressure.onSessionPaused();
                assert(!pressure.hasFreshMeasurement(testMillis));
                testMillis = 7200;
                pressure.onSessionRunning();
                assert(!pressure.hasFreshMeasurement(testMillis));
                pressure.update();
                testMillis = 7500;
                pressure.onSessionPaused();
                testMillis = 8500;
                pressure.onSessionRunning();
                pressure.update();
                testMillis = 9000;
                pressure.update(); // 1000 ms of active calibration time
                testMillis = 9100;
                pressure.update();
                testMillis = 9300;
                pressure.onSessionPaused();
                testMillis = 12300;
                pressure.onSessionRunning();
                pressure.update();
                Wire.shortRead = true;
                testMillis = 13000;
                pressure.update(); // boundary read fails, but earlier readings must survive
                assert(!pressure.isLastReadValid());
                assert(pressure.hasCompletedBubbleActivityWindow());
                const auto& measuredWindow = pressure.completedBubbleActivityWindow();
                assert(measuredWindow.completedAtMs == 13000);
                assert(measuredWindow.pressureSampleCount == 2);
                assert(measuredWindow.bubbleCount == 0);
                assert(measuredWindow.averagePressureDeltaPa == 0.0f);
                pressure.acknowledgeCompletedBubbleActivityWindow();

                testMillis = 14000;
                pressure.update();
                assert(!pressure.hasCompletedBubbleActivityWindow());
                assert(pressure.unobservedBubbleActivityWindowCount() == 1);
                testMillis = 14100;
                Wire.shortRead = false;
                Wire.response = responseFor(8208);
                pressure.update();
                assert(pressure.hasFreshMeasurement(testMillis));
                testMillis = 15000;
                pressure.update();
                assert(pressure.completedBubbleActivityWindow().averagePressureDeltaPa > 0.9f);
                pressure.onSessionStopped();
                assert(!pressure.hasFreshMeasurement(testMillis));
                assert(!pressure.hasCompletedBubbleActivityWindow());
            }

            int main()
            {
                assert(Lwlp5000Driver::decodePressureRaw(0x80, 0x00) == 8192);
                assert(closeTo(Lwlp5000Driver::pressureRawToPa(0), -500.0f));
                assert(closeTo(Lwlp5000Driver::pressureRawToPa(8192), 0.0f));
                assert(closeTo(Lwlp5000Driver::pressureRawToPa(16383), 500.0f));
                assert(closeTo(Lwlp5000Driver::pressureRawToPa(4096), -250.0f));
                assert(closeTo(Lwlp5000Driver::pressureRawToPa(12288), 250.0f));
                assert(closeTo(Lwlp5000Driver::pressureRawToPa(9799), 98.07f));
                assert(!closeTo(Lwlp5000Driver::pressureRawToPa(9799), 117.7f));

                TwoWire wire;
                Lwlp5000Driver driver(wire);
                wire.response = responseFor(8765); // approximately +35 Pa
                assert(driver.begin());
                assert(wire.began);
                assert(wire.lastAddress == 0x00);
                // begin() only probes I2C; it neither commands nor reads a sample.
                assert(wire.tx.empty());

                Lwlp5000Sample first = driver.read();
                assert(first.valid && first.error == Lwlp5000ReadError::NONE);
                assert(closeTo(first.pressurePa, 35.0f));
                assert(closeTo(first.temperatureC, 22.5f));
                assert((wire.tx == std::vector<uint8_t>{0xAA, 0x00, 0x80}));
                Lwlp5000Sample second = driver.read();
                assert(second.valid && closeTo(second.pressurePa, 35.0f));

                // The datasheet exposes a status byte but does not define these
                // bits as reasons to reject a complete sample. Preserve it only.
                wire.response = responseFor(8192, 0x20);
                Lwlp5000Sample statusSample = driver.read();
                assert(statusSample.valid && statusSample.status == 0x20);
                assert(statusSample.error == Lwlp5000ReadError::NONE);

                wire.shortRead = true;
                Lwlp5000Sample shortRead = driver.read();
                assert(!shortRead.valid);
                assert(shortRead.error == Lwlp5000ReadError::SHORT_READ);
                wire.shortRead = false;

                wire.failWrite = true;
                Lwlp5000Sample commandFailure = driver.read();
                assert(!commandFailure.valid);
                assert(commandFailure.error == Lwlp5000ReadError::COMMAND_FAILED);

                TwoWire missingWire;
                missingWire.failTransmission = true;
                Lwlp5000Driver missing(missingWire);
                assert(!missing.begin());
                Lwlp5000Sample notInitialized = missing.read();
                assert(!notInitialized.valid);
                assert(notInitialized.error == Lwlp5000ReadError::NOT_INITIALIZED);
                runtimeLifecycle();
                return 0;
            }
        """))
        cls.executable = temporary / "lwlp5000_driver_test"
        subprocess.run([
            "g++", "-std=c++11", "-Wall", "-Wextra", "-Werror",
            "-I", str(temporary), "-I", str(ROOT / "include"),
            str(harness), str(ROOT / "src/sensors/Lwlp5000Driver.cpp"),
            str(ROOT / "src/sensors/PressureSensor.cpp"),
            str(ROOT / "src/sensors/PressureBubbleDetector.cpp"),
            str(ROOT / "src/sensors/BubbleActivityAggregator.cpp"),
            str(ROOT / "src/config/SensorConfig.cpp"),
            "-o", str(cls.executable),
        ], check=True)

    @classmethod
    def tearDownClass(cls):
        cls._temporary_directory.cleanup()

    def test_conversion_protocol_and_no_boot_tare(self):
        subprocess.run([str(self.executable)], check=True)

    def test_pressure_range_cannot_regress_to_600_pa(self):
        self.assertIn("PRESSURE_MIN_PA = -500.0f", HEADER)
        self.assertIn("PRESSURE_MAX_PA = 500.0f", HEADER)
        self.assertNotIn("600", HEADER + SOURCE)

    def test_temperature_conversion_matches_datasheet(self):
        self.assertIn("TEMPERATURE_SPAN_C = 125.0f", HEADER)
        self.assertIn("TEMPERATURE_RAW_RANGE = 65536.0f", HEADER)
        self.assertNotIn("STATUS_INVALID_MASK", HEADER + SOURCE)

    def test_external_dfrobot_dependency_is_removed(self):
        self.assertNotIn("DFRobot_LWLP", PLATFORMIO + HEADER + SOURCE)


if __name__ == "__main__":
    unittest.main()
