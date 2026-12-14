#pragma once

#include <stddef.h>
#include <stdint.h>
#ifdef ARDUINO
#include <Arduino.h>
#endif
#include "config/SensorConfig.h"


constexpr char DEVICE_ID[] = "FERM-01";

#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "0.0.0"
#endif
constexpr char FIRMWARE_VERSION_STRING[] = FIRMWARE_VERSION;


constexpr unsigned long SERIAL_BAUD_RATE = 115200;


// Pins
// Use the Nano board aliases in firmware so these never get confused with raw
// ESP32 GPIO numbers. Numeric fallbacks keep the host-only C++ tests portable.
#ifdef ARDUINO
constexpr uint8_t ONE_WIRE_PIN = D2;          // GPIO5
constexpr uint8_t MEASUREMENT_BUTTON_PIN = D6; // GPIO9
constexpr uint8_t STATUS_LED_PIN = D4;         // GPIO7
constexpr uint8_t SENSOR_ERROR_LED_PIN = D5;   // GPIO8
constexpr uint8_t SESSION_LED_PIN = D3;        // GPIO6
#else
constexpr uint8_t ONE_WIRE_PIN = 2;
constexpr uint8_t MEASUREMENT_BUTTON_PIN = 6;
constexpr uint8_t STATUS_LED_PIN = 4;
constexpr uint8_t SENSOR_ERROR_LED_PIN = 5;
constexpr uint8_t SESSION_LED_PIN = 3;
#endif


// Temperature
constexpr unsigned long TEMPERATURE_INTERVAL_MS = 60000;
constexpr uint32_t TEMPERATURE_HEARTBEAT_MS = 300000;
constexpr float TEMPERATURE_SEND_DELTA_C = SensorConfig::DEFAULT_TEMPERATURE_SEND_DELTA_C;


// Pressure sampling and diagnostics
constexpr unsigned long PRESSURE_SAMPLE_INTERVAL_MS = SensorConfig::DEFAULT_SAMPLE_INTERVAL_MS;
constexpr unsigned long PRESSURE_INIT_RETRY_INTERVAL_MS = 5000;
// Event diagnostics are useful during normal operation and are independent of
// the high-frequency raw sample stream.
constexpr bool PRESSURE_DIAGNOSTICS_ENABLED = SensorConfig::DEFAULT_EVENT_DIAGNOSTICS;
// Enable only temporarily for sensor development/calibration. This emits one
// PRESSURE,<millis>,<pressure> line for every pressure sample.
constexpr bool PRESSURE_RAW_DIAGNOSTICS_ENABLED = SensorConfig::DEFAULT_RAW_PRESSURE_DIAGNOSTICS;

// Pressure calibration and technical bubble detection
constexpr unsigned long PRESSURE_CALIBRATION_MS = SensorConfig::DEFAULT_CALIBRATION_MS;
constexpr float BUBBLE_MIN_TRIGGER_DELTA_PA = SensorConfig::DEFAULT_MIN_TRIGGER_DELTA_PA;
constexpr float BUBBLE_NOISE_FACTOR = SensorConfig::DEFAULT_NOISE_FACTOR;
constexpr float BUBBLE_RELEASE_FACTOR = SensorConfig::DEFAULT_RELEASE_FACTOR;
constexpr unsigned long BUBBLE_MIN_DURATION_MS = SensorConfig::DEFAULT_MIN_DURATION_MS;
constexpr unsigned long BUBBLE_MAX_DURATION_MS = SensorConfig::DEFAULT_MAX_DURATION_MS;
constexpr unsigned long BUBBLE_REFRACTORY_MS = SensorConfig::DEFAULT_REFRACTORY_MS;
constexpr unsigned long BUBBLE_ACTIVITY_WINDOW_MS = SensorConfig::DEFAULT_ACTIVITY_WINDOW_MS;
constexpr size_t MEASUREMENT_OUTBOX_CAPACITY = 384;
constexpr unsigned long MEASUREMENT_ACK_TIMEOUT_MS = 5000;
constexpr uint32_t MEASUREMENT_SEQUENCE_BLOCK_SIZE = 65536U;
// Migration away from legacy, reboot-local sequences: deployed devices used
// low values, so the first persistent allocation starts in a safely separated
// range rather than risking reuse of an already accepted sequence.
constexpr uint32_t MEASUREMENT_SEQUENCE_INITIAL_START = 0x01000000U;
constexpr float PRESSURE_BASELINE_TRACKING_ALPHA = SensorConfig::DEFAULT_BASELINE_TRACKING_ALPHA;


// Status / Heartbeat
constexpr unsigned long HEARTBEAT_INTERVAL_MS = 60000;


// Sensor checks
// Readiness is cheap to evaluate once a temperature measurement has completed.
// Recovery requests are rate limited. Known ROMs are retried directly; only
// missing assignments require bounded, incremental discovery.
constexpr unsigned long SENSOR_CHECK_INTERVAL_MS = 1000;
constexpr unsigned long SENSOR_RECOVERY_SCAN_INTERVAL_MS = 5000;


// LEDs
constexpr unsigned long INIT_LED_BLINK_INTERVAL_MS = 250;

constexpr unsigned long STATUS_LED_BLINK_INTERVAL_MS = 500;

constexpr unsigned long SESSION_LED_BLINK_INTERVAL_MS = 1000;


// Normal sensor error
constexpr unsigned long ERROR_LED_BLINK_INTERVAL_MS = 100;


// WiFi / network unavailable
constexpr unsigned long NETWORK_ERROR_LED_BLINK_INTERVAL_MS = 500;

// WiFi is available, but the backend connection/registration is not.
constexpr unsigned long BACKEND_ERROR_LED_BLINK_INTERVAL_MS = 1500;

// Gateway lookup/reconnect policy
// Three attempts recreate the socket; three such cycles escalate to WiFi.
constexpr uint8_t WIFI_RECOVERY_FAILURE_THRESHOLD = 9;
constexpr unsigned long GATEWAY_DISCOVERY_RETRY_INTERVAL_MS = 10000;
