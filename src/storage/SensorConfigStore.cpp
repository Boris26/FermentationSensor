#include "storage/SensorConfigStore.h"
#include "network/Log.h"
#include <cstring>

namespace {
constexpr char KEY[] = "sensor_config_v1";
constexpr uint32_t MAGIC = 0x53434647UL;
static_assert(sizeof(LogLevel) == sizeof(bool), "v2 record log-level field size");
struct Header { uint32_t magic; uint16_t version; uint16_t size; };
struct Record { Header header; SensorConfig config; };

// V2 and V3 share the same layout. V4 appends two uint32_t fields.
constexpr size_t LEGACY_V3_SIZE = 264;
static_assert(offsetof(SensorConfig, temperatureSampleIntervalSeconds) == LEGACY_V3_SIZE,
    "v2/v3 config prefix layout changed");
static_assert(sizeof(SensorConfig) == LEGACY_V3_SIZE + 2 * sizeof(uint32_t),
    "v4 config record layout changed");
struct LegacyRecordV3 { Header header; unsigned char config[LEGACY_V3_SIZE]; };
struct LegacyV1 {
    bool eventDiagnosticsEnabled;
    bool rawPressureDiagnosticsEnabled;
    uint32_t sampleIntervalMs;
    uint32_t calibrationMs;
    float minTriggerDeltaPa;
    float noiseFactor;
    float releaseFactor;
    uint32_t minDurationMs;
    uint32_t maxDurationMs;
    uint32_t refractoryMs;
    float baselineTrackingAlpha;
    uint32_t bubbleActivityWindowMs;
    float temperatureSendDeltaC;
    bool remoteLoggingEnabled;
    bool extendedRemoteLogging;
    char remoteLoggingUrl[192];
};
struct LegacyRecordV1 { Header header; LegacyV1 config; };
static_assert(offsetof(Record, config) == sizeof(Header), "config header layout changed");

void normalizeStoredWindow(SensorConfig& config)
{
    const uint32_t previous = config.bubbleActivityWindowMs;
    // Older releases allowed fractional seconds. Preserve every other field,
    // and leave current NVS records untouched until an explicit config save.
    if (previous > 0 && previous <= 3600000 && previous % 1000 != 0) {
        config.bubbleActivityWindowMs = ((previous + 999U) / 1000U) * 1000U;
        LOG(WARN, "Configuration", "STORED_WINDOW_NORMALIZED old_ms=%lu runtime_ms=%lu",
            static_cast<unsigned long>(previous), static_cast<unsigned long>(config.bubbleActivityWindowMs));
    }
}
}

bool SensorConfigStore::load(SensorConfig& config, bool& found)
{
    found = _storage.exists(KEY);
    if (!found) return true;

    SensorConfig loaded = SensorConfig::defaults();
    bool migrate = false;
    Record record = {};
    if (_storage.getBytes(KEY, &record, sizeof(record))) {
        if (record.header.magic != MAGIC || record.header.version != SensorConfig::VERSION ||
            record.header.size != sizeof(SensorConfig)) return false;
        loaded = record.config;
    } else {
        LegacyRecordV3 previous = {};
        if (_storage.getBytes(KEY, &previous, sizeof(previous))) {
            if (previous.header.magic != MAGIC || previous.header.size != LEGACY_V3_SIZE ||
                (previous.header.version != 2 && previous.header.version != 3)) return false;
            std::memcpy(&loaded, previous.config, LEGACY_V3_SIZE);
            if (previous.header.version == 2) {
                // The uint8_t-backed level occupies the previous boolean's byte.
                const auto extended = static_cast<uint8_t>(loaded.logLevel);
                if (extended > 1) return false;
                loaded.logLevel = extended ? LogLevel::DEBUG : LogLevel::INFO;
            }
        } else {
            LegacyRecordV1 legacy = {};
            if (!_storage.getBytes(KEY, &legacy, sizeof(legacy)) ||
                legacy.header.magic != MAGIC || legacy.header.version != 1 ||
                legacy.header.size != sizeof(LegacyV1)) return false;
            loaded.eventDiagnosticsEnabled = legacy.config.eventDiagnosticsEnabled;
            loaded.rawPressureDiagnosticsEnabled = legacy.config.rawPressureDiagnosticsEnabled;
            loaded.sampleIntervalMs = legacy.config.sampleIntervalMs;
            loaded.calibrationMs = legacy.config.calibrationMs;
            loaded.minTriggerDeltaPa = legacy.config.minTriggerDeltaPa;
            loaded.noiseFactor = legacy.config.noiseFactor;
            loaded.releaseFactor = legacy.config.releaseFactor;
            loaded.minDurationMs = legacy.config.minDurationMs;
            loaded.maxDurationMs = legacy.config.maxDurationMs;
            loaded.refractoryMs = legacy.config.refractoryMs;
            loaded.baselineTrackingAlpha = legacy.config.baselineTrackingAlpha;
            loaded.bubbleActivityWindowMs = legacy.config.bubbleActivityWindowMs;
            loaded.temperatureSendDeltaC = legacy.config.temperatureSendDeltaC;
            loaded.remoteLoggingEnabled = legacy.config.remoteLoggingEnabled;
            loaded.logLevel = legacy.config.extendedRemoteLogging ? LogLevel::DEBUG : LogLevel::INFO;
            std::memcpy(loaded.remoteLoggingUrl, legacy.config.remoteLoggingUrl, sizeof(loaded.remoteLoggingUrl));
        }
        migrate = true;
    }

    const uint32_t storedWindowMs = loaded.bubbleActivityWindowMs;
    const char* error = nullptr;
    normalizeStoredWindow(loaded);
    if (!loaded.validate(error)) return false;
    config = loaded;
    if (migrate) {
        // Preserve the stored window value. Rounding legacy fractions remains
        // a runtime conversion until the user explicitly saves settings.
        loaded.bubbleActivityWindowMs = storedWindowMs;
        if (!saveAndVerify(loaded))
            LOG(WARN, "Configuration", "SENSOR_CONFIG_MIGRATION_SAVE_FAILED using_loaded_config=true");
    }
    return true;
}

bool SensorConfigStore::saveAndVerify(const SensorConfig& config)
{
    Record written = {};
    written.header = {MAGIC, SensorConfig::VERSION, sizeof(SensorConfig)};
    written.config = config;
    if (!_storage.setBytes(KEY, &written, sizeof(written))) return false;
    Record read = {};
    return _storage.getBytes(KEY, &read, sizeof(read)) &&
        std::memcmp(&written, &read, sizeof(written)) == 0;
}
