from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).parents[1]
HTTP = (ROOT / "src/network/ConfigHttpServer.cpp").read_text()
PAGE = (ROOT / "src/network/ConfigPage.h").read_text()
STORE = (ROOT / "src/storage/SensorConfigStore.cpp").read_text()
SERVICE = (ROOT / "src/config/SensorConfigService.cpp").read_text()
PRESSURE = (ROOT / "src/sensors/PressureSensor.cpp").read_text()
PRESSURE_H = (ROOT / "include/sensors/PressureSensor.h").read_text()
TEMP_H = (ROOT / "include/sensors/TemperatureSensor.h").read_text()

class SensorConfigTests(unittest.TestCase):
    def test_defaults_and_validation_are_host_tested(self):
        source = r'''
#include "config/SensorConfig.h"
#include <cassert>
#include <limits>
#include <initializer_list>
int main() {
 auto c=SensorConfig::defaults(); const char* e=nullptr;
 assert(c.eventDiagnosticsEnabled && !c.rawPressureDiagnosticsEnabled && c.validate(e));
 c.minDurationMs=4000; c.maxDurationMs=3000; assert(!c.validate(e));
 c=SensorConfig::defaults(); c.noiseFactor=std::numeric_limits<float>::quiet_NaN(); assert(!c.validate(e));
 c=SensorConfig::defaults(); c.releaseFactor=std::numeric_limits<float>::infinity(); assert(!c.validate(e));
 c=SensorConfig::defaults();
 assert(c.temperatureSampleIntervalSeconds==30 && c.temperatureSupportIntervalMinutes==300);
 for (auto seconds : {0U, 4U, 3601U, UINT32_MAX}) {
     c.temperatureSampleIntervalSeconds=seconds; assert(!c.validate(e));
 }
 c.temperatureSampleIntervalSeconds=5; assert(c.validate(e));
 c.temperatureSampleIntervalSeconds=3600; assert(c.validate(e));
 for (auto minutes : {0U, 10081U, UINT32_MAX}) {
     c.temperatureSupportIntervalMinutes=minutes; assert(!c.validate(e));
 }
 c.temperatureSupportIntervalMinutes=1; assert(c.validate(e));
 c.temperatureSupportIntervalMinutes=10080; assert(c.validate(e));
}'''
        with tempfile.TemporaryDirectory() as d:
            p=Path(d); (p/'test.cpp').write_text(source)
            subprocess.run(['g++','-std=c++17','-I',str(ROOT/'include'),str(p/'test.cpp'),str(ROOT/'src/config/SensorConfig.cpp'),'-o',str(p/'t')],check=True)
            subprocess.run([str(p/'t')],check=True)

    def test_persistence_migration_preserves_config_and_log_level_is_independent(self):
        storage = r'''
#pragma once
#include <cstddef>
#include <cstring>
#include <vector>
class FlashStorage {
public:
    bool writable = true;
    unsigned writes = 0;
    std::vector<unsigned char> data;
    bool exists(const char*) const { return !data.empty(); }
    bool getBytes(const char*, void* value, size_t size) const {
        if (size != data.size()) return false;
        std::memcpy(value, data.data(), size);
        return true;
    }
    bool setBytes(const char*, const void* value, size_t size) {
        if (!writable) return false;
        ++writes;
        const auto* bytes = static_cast<const unsigned char*>(value);
        data.assign(bytes, bytes + size);
        return true;
    }
};
'''
        harness = r'''
#include "config/SensorConfigService.h"
#include "network/Log.h"
#include <cassert>
#include <cstddef>
struct Target : SensorConfigTarget {
    unsigned applies = 0;
    unsigned intervalApplies = 0;
    void applyTemperatureIntervals(const SensorConfig&) override { ++intervalApplies; }
    void applySensorConfig(const SensorConfig&) override { ++applies; }
};
int main() {
    FlashStorage flash;
    SensorConfigStore store(flash);
    Target target;
    SensorConfigService service(store, target);
    Log::output().sink = [](void*, LogLevel, const char*, const char*) {};
    assert(service.begin() && target.applies == 1 && service.get().logLevel == LogLevel::INFO);
    SensorConfig candidate = service.get();
    candidate.logLevel = LogLevel::DEBUG;
    const char* error = nullptr;
    flash.writable = false;
    assert(service.update(candidate, error) == SensorConfigUpdateResult::STORAGE_ERROR);
    assert(!Log::enabled(LogLevel::DEBUG) && target.applies == 1);
    flash.writable = true;
    assert(service.update(candidate, error) == SensorConfigUpdateResult::CHANGED);
    assert(Log::enabled(LogLevel::DEBUG) && target.applies == 1);
    assert(service.update(candidate, error) == SensorConfigUpdateResult::UNCHANGED && flash.writes == 1);

    SensorConfig loaded;
    bool found;
    assert(store.load(loaded, found) && found && loaded == candidate);
    constexpr size_t headerSize = 8;
    const auto setPreviousRecord = [&](const SensorConfig& old, uint16_t version) {
        assert(store.saveAndVerify(old));
        constexpr uint16_t oldConfigSize = 264;
        flash.data.resize(headerSize + oldConfigSize);
        std::memcpy(flash.data.data() + 4, &version, sizeof(version));
        std::memcpy(flash.data.data() + 6, &oldConfigSize, sizeof(oldConfigSize));
    };
    // V2 uses a boolean in the byte now used for the log level.
    for (unsigned extended : {0U, 1U}) {
        setPreviousRecord(candidate, 2);
        flash.data[headerSize + offsetof(SensorConfig, logLevel)] = extended;
        SensorConfig expected = candidate;
        expected.logLevel = extended ? LogLevel::DEBUG : LogLevel::INFO;
        const unsigned before = flash.writes;
        assert(store.load(loaded, found) && loaded == expected && flash.writes == before + 1);
        assert(store.load(loaded, found) && loaded == expected && flash.writes == before + 1);
    }

    SensorConfig old = SensorConfig::defaults();
    old.eventDiagnosticsEnabled = false;
    old.rawPressureDiagnosticsEnabled = true;
    old.sampleIntervalMs = 777;
    old.calibrationMs = 123456;
    old.minTriggerDeltaPa = 0.75f;
    old.noiseFactor = 6.25f;
    old.releaseFactor = 0.33f;
    old.minDurationMs = 150;
    old.maxDurationMs = 2470;
    old.refractoryMs = 625;
    old.baselineTrackingAlpha = 0.02f;
    old.bubbleActivityWindowMs = 71000;
    old.temperatureSendDeltaC = 2.25f;
    old.remoteLoggingEnabled = false;
    old.logLevel = LogLevel::WARN;
    std::strcpy(old.remoteLoggingUrl, "http://legacy/logger");
    old.temperatureHysteresisC = 1.1f;
    old.minimumHeatingOnTimeSeconds = 41;
    old.minimumHeatingOffTimeSeconds = 42;
    old.temperatureMeasurementMaxAgeMs = 95000;
    old.temperatureControlStateMaxAgeMs = 72000;
    setPreviousRecord(old, 3);

    const unsigned beforeMigration = flash.writes;
    const auto previousRecord = flash.data;
    flash.writable = false;
    assert(store.load(loaded, found) && loaded == old);
    assert(flash.data == previousRecord && flash.writes == beforeMigration);
    flash.writable = true;
    SensorConfigService migrated(store, target);
    assert(migrated.begin() && target.applies == 2 && migrated.get() == old);
    assert(flash.writes == beforeMigration + 1);
    assert(flash.data.size() == headerSize + sizeof(SensorConfig));
    uint16_t version;
    std::memcpy(&version, flash.data.data() + 4, sizeof(version));
    assert(version == 4);

    candidate = migrated.get();
    candidate.temperatureSampleIntervalSeconds = 90;
    candidate.temperatureSupportIntervalMinutes = 180;
    assert(migrated.update(candidate, error) == SensorConfigUpdateResult::CHANGED);
    assert(target.applies == 2 && target.intervalApplies == 1);
    const unsigned beforeRestart = flash.writes;
    assert(migrated.update(candidate, error) == SensorConfigUpdateResult::UNCHANGED);
    SensorConfigService restarted(store, target);
    assert(restarted.begin() && restarted.get() == candidate && flash.writes == beforeRestart);
    assert(!Log::enabled(LogLevel::INFO) && Log::enabled(LogLevel::WARN));

    struct V1Config {
        bool eventDiagnosticsEnabled, rawPressureDiagnosticsEnabled;
        uint32_t sampleIntervalMs, calibrationMs;
        float minTriggerDeltaPa, noiseFactor, releaseFactor;
        uint32_t minDurationMs, maxDurationMs, refractoryMs;
        float baselineTrackingAlpha;
        uint32_t bubbleActivityWindowMs;
        float temperatureSendDeltaC;
        bool remoteLoggingEnabled, extendedRemoteLogging;
        char remoteLoggingUrl[192];
    };
    struct V1Record { uint32_t magic; uint16_t version, size; V1Config config; };
    const V1Record v1 = {0x53434647UL, 1, sizeof(V1Config), {
        false, true, 777, 123456, 0.75f, 6.25f, 0.33f, 150, 2470, 625, 0.02f,
        71000, 2.25f, false, true, "http://legacy/logger"
    }};
    const auto* v1Bytes = reinterpret_cast<const unsigned char*>(&v1);
    flash.data.assign(v1Bytes, v1Bytes + sizeof(v1));
    SensorConfig expectedV1 = old;
    const SensorConfig defaults = SensorConfig::defaults();
    expectedV1.logLevel = LogLevel::DEBUG;
    expectedV1.temperatureHysteresisC = defaults.temperatureHysteresisC;
    expectedV1.minimumHeatingOnTimeSeconds = defaults.minimumHeatingOnTimeSeconds;
    expectedV1.minimumHeatingOffTimeSeconds = defaults.minimumHeatingOffTimeSeconds;
    expectedV1.temperatureMeasurementMaxAgeMs = defaults.temperatureMeasurementMaxAgeMs;
    expectedV1.temperatureControlStateMaxAgeMs = defaults.temperatureControlStateMaxAgeMs;
    const unsigned beforeV1 = flash.writes;
    assert(store.load(loaded, found) && loaded == expectedV1 && flash.writes == beforeV1 + 1);
    assert(store.load(loaded, found) && loaded == expectedV1 && flash.writes == beforeV1 + 1);

    // Records accepted by earlier firmware must not lose unrelated settings.
    candidate.sampleIntervalMs=777;
    candidate.temperatureSendDeltaC=2.25f;
    candidate.temperatureHysteresisC=1.1f;
    for (uint32_t oldWindow : {500U, 1500U, 3599999U}) {
        candidate.bubbleActivityWindowMs=oldWindow;
        assert(!candidate.validate(error)); // new POST remains strict
        assert(store.saveAndVerify(candidate)); // model previously accepted NVS
        const auto persisted=flash.data;
        const unsigned writes=flash.writes;
        assert(store.load(loaded,found) && found);
        SensorConfig expected=candidate;
        expected.bubbleActivityWindowMs=((oldWindow+999U)/1000U)*1000U;
        assert(loaded==expected && loaded.validate(error));
        assert(flash.data==persisted && flash.writes==writes);
    }
    candidate.bubbleActivityWindowMs=0;
    assert(store.saveAndVerify(candidate));
    assert(!store.load(loaded,found)); // never repair genuinely invalid data
}
'''
        with tempfile.TemporaryDirectory() as name:
            directory = Path(name)
            (directory / "storage").mkdir()
            (directory / "storage/FlashStorage.h").write_text(storage)
            (directory / "test.cpp").write_text(harness)
            binary = directory / "test"
            subprocess.run([
                "g++", "-std=c++11", "-Wall", "-Wextra", "-Werror",
                "-I", str(directory), "-I", str(ROOT / "include"), str(directory / "test.cpp"),
                str(ROOT / "src/config/SensorConfig.cpp"), str(ROOT / "src/config/SensorConfigService.cpp"),
                str(ROOT / "src/storage/SensorConfigStore.cpp"), "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True)

    def test_single_versioned_verified_record(self):
        self.assertIn('"sensor_config_v1"', STORE)
        self.assertIn('MAGIC', STORE); self.assertIn('VERSION', STORE)
        self.assertIn('memcmp(&written, &read', STORE)

    def test_service_only_applies_after_verified_save_and_skips_identical(self):
        self.assertLess(SERVICE.index('saveAndVerify(config)'), SERVICE.index('_config = config'))
        self.assertIn('config == _config', SERVICE)

    def test_http_state_guards_and_protected_fields(self):
        self.assertIn('MeasurementState::IDLE', HTTP)
        self.assertIn('409', HTTP)
        for field in ('deviceId','ssid','password','sequence','ackTimeout'):
            self.assertIn(f'"{field}"', HTTP)

    def test_html_binds_both_interval_fields(self):
        for field in ("temperatureSampleIntervalSeconds", "temperatureSupportIntervalMinutes"):
            self.assertIn(f'id="{field}"', PAGE)
        for key in ("sampleIntervalSeconds", "supportIntervalMinutes"):
            self.assertIn(f"c.temperature.{key}", PAGE)
            self.assertIn(f"{key}:Number(", PAGE)

    def test_api_never_serializes_wifi_secrets(self):
        section=HTTP[HTTP.index('String configJson'):HTTP.index('const char* measurementStateName')]
        self.assertNotIn('ssid',section.lower()); self.assertNotIn('password',section.lower())

    def test_live_status_exposes_sensor_ids_and_errors(self):
        self.assertIn('GET /api/status', HTTP)
        self.assertIn('ambientId', HTTP)
        self.assertIn('beerId', HTTP)
        self.assertIn('errors', HTTP)
        self.assertIn("fetch('/api/status'", PAGE)
        self.assertIn('ambientHealth', PAGE)
        self.assertIn('beerHealth', PAGE)
        self.assertIn('firmwareVersion', HTTP)
        self.assertIn('firmwareVersion', PAGE)
        self.assertIn('Firmwareversion', PAGE)

    def test_pressure_runtime_errors_are_tracked_for_status_page(self):
        self.assertIn('_lastReadError = sample.error', PRESSURE)
        self.assertIn('getLastReadErrorName', PRESSURE)
        self.assertIn('hasReadAttempted', PRESSURE_H)
        self.assertIn('isLastReadValid', PRESSURE_H)

    def test_temperature_ids_and_cached_health_are_read_only(self):
        self.assertIn('getAmbientSensorId() const', TEMP_H)
        self.assertIn('getBeerSensorId() const', TEMP_H)
        self.assertIn('isLastMeasurementValid() const', TEMP_H)

    def test_boolean_parser_is_strict(self):
        source = r'''
#include "network/BoundedJson.h"
#include <cassert>
#include <cstring>
#include <initializer_list>
int main() {
    BoundedJson::Document document;
    bool value = false;
    const char* malformed = "{\"enabled\":trueXYZ}";
    assert(!document.parse(malformed, std::strlen(malformed)));
    for (const char* json : {"{\"enabled\":\"true\"}", "{\"enabled\":1}", "{\"enabled\":null}"}) {
        assert(document.parse(json, std::strlen(json)));
        assert(!document.root().member("enabled").boolean(value));
    }
    const char* valid = "{\"enabled\":true}";
    assert(document.parse(valid, std::strlen(valid)));
    assert(document.root().member("enabled").boolean(value) && value);
    valid = "{\"enabled\":false}";
    assert(document.parse(valid, std::strlen(valid)));
    assert(document.root().member("enabled").boolean(value) && !value);
}'''
        with tempfile.TemporaryDirectory() as name:
            directory = Path(name)
            harness = directory / "booleans.cpp"
            harness.write_text(source)
            executable = directory / "booleans"
            subprocess.run([
                "g++", "-std=c++14", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "include"),
                str(harness), str(ROOT / "src/network/BoundedJson.cpp"), "-o", str(executable),
            ], check=True)
            subprocess.run([str(executable)], check=True)

    def test_page_is_self_contained_and_defaults_do_not_post(self):
        self.assertNotIn('https://cdn.', PAGE)
        self.assertIn('http://192.168.178.72:9428/insert/jsonline', PAGE)
        self.assertIn("defaults.onclick=()=>fill(defaults)", PAGE)
        self.assertIn("fetch('/api/config'", PAGE)
        self.assertIn("fetch('/api/log-level'", PAGE)

if __name__ == '__main__': unittest.main()
