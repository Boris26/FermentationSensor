#include "storage/SensorConfigStore.h"
#include <cstring>

namespace {
constexpr char KEY[] = "sensor_config_v1";
constexpr uint32_t MAGIC = 0x53434647UL;
struct Record { uint32_t magic; uint16_t version; uint16_t size; SensorConfig config; };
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
struct LegacyRecord { uint32_t magic; uint16_t version; uint16_t size; LegacyV1 config; };
}

bool SensorConfigStore::load(SensorConfig& config, bool& found)
{
    found = _storage.exists(KEY);
    if (!found) return true;

    LegacyRecord legacy = {};
    if (_storage.getBytes(KEY, &legacy, sizeof(legacy))) {
        if (legacy.magic == MAGIC && legacy.version == 1 && legacy.size == sizeof(LegacyV1)) {
            SensorConfig migrated = SensorConfig::defaults();
            migrated.eventDiagnosticsEnabled = legacy.config.eventDiagnosticsEnabled;
            migrated.rawPressureDiagnosticsEnabled = legacy.config.rawPressureDiagnosticsEnabled;
            migrated.sampleIntervalMs = legacy.config.sampleIntervalMs;
            migrated.calibrationMs = legacy.config.calibrationMs;
            migrated.minTriggerDeltaPa = legacy.config.minTriggerDeltaPa;
            migrated.noiseFactor = legacy.config.noiseFactor;
            migrated.releaseFactor = legacy.config.releaseFactor;
            migrated.minDurationMs = legacy.config.minDurationMs;
            migrated.maxDurationMs = legacy.config.maxDurationMs;
            migrated.refractoryMs = legacy.config.refractoryMs;
            migrated.baselineTrackingAlpha = legacy.config.baselineTrackingAlpha;
            migrated.bubbleActivityWindowMs = legacy.config.bubbleActivityWindowMs;
            migrated.temperatureSendDeltaC = legacy.config.temperatureSendDeltaC;
            migrated.remoteLoggingEnabled = legacy.config.remoteLoggingEnabled;
            migrated.extendedRemoteLogging = legacy.config.extendedRemoteLogging;
            std::memcpy(migrated.remoteLoggingUrl, legacy.config.remoteLoggingUrl, sizeof(migrated.remoteLoggingUrl));
            const char* error = nullptr;
            if (!migrated.validate(error)) return false;
            config = migrated;
            return saveAndVerify(config);
        }
    }

    Record record = {};
    if (!_storage.getBytes(KEY, &record, sizeof(record))) return false;
    const char* error = nullptr;
    if (record.magic != MAGIC || record.version != SensorConfig::VERSION ||
        record.size != sizeof(SensorConfig) || !record.config.validate(error)) return false;
    config = record.config;
    return true;
}

bool SensorConfigStore::saveAndVerify(const SensorConfig& config)
{
    Record written = {};
    written.magic = MAGIC; written.version = SensorConfig::VERSION;
    written.size = sizeof(SensorConfig); written.config = config;
    if (!_storage.setBytes(KEY, &written, sizeof(written))) return false;
    Record read = {};
    return _storage.getBytes(KEY, &read, sizeof(read)) &&
        std::memcmp(&written, &read, sizeof(written)) == 0;
}
