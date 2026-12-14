#include "config/SensorConfigService.h"
#include "network/Log.h"

bool SensorConfigService::begin()
{
    SensorConfig loaded;
    bool found = false;
    const bool valid = _store.load(loaded, found);
    _config = valid && found ? loaded : SensorConfig::defaults();
    Log::setMinimum(_config.logLevel);
    if (!valid && found) LOG(WARN, "Configuration", "SENSOR_CONFIG_INVALID using_defaults=true");
    else LOG(INFO, "Configuration", found ? "SENSOR_CONFIG_LOADED" : "SENSOR_CONFIG_DEFAULTS");
    _target.applySensorConfig(_config);
    return true;
}

SensorConfigUpdateResult SensorConfigService::update(const SensorConfig& config, const char*& error)
{
    if (!config.validate(error)) return SensorConfigUpdateResult::INVALID;
    if (config == _config) return SensorConfigUpdateResult::UNCHANGED;
    if (!_store.saveAndVerify(config)) {
        LOG(ERROR, "Configuration", "SENSOR_CONFIG_SAVE_FAILED");
        return SensorConfigUpdateResult::STORAGE_ERROR;
    }
    SensorConfig previous = _config;
    _config = config;
    Log::setMinimum(_config.logLevel);
    previous.logLevel = _config.logLevel;
    if (previous != _config) _target.applySensorConfig(_config);
    LOG(INFO, "Configuration", "SENSOR_CONFIG_SAVED log_level=%s", logLevelName(_config.logLevel));
    return SensorConfigUpdateResult::CHANGED;
}
