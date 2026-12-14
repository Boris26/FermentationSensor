#include "storage/GatewayEndpointStore.h"
#include "network/Log.h"

#include <cstring>

GatewayEndpointStore::GatewayEndpointStore(FlashStorage& storage) : _storage(storage) {}

bool GatewayEndpointStore::begin()
{
    _initialized = true;
    LOG(DEBUG, "Storage", "GatewayEndpointStore: cache ready.");
    return true;
}

GatewayEndpoint GatewayEndpointStore::load() const
{
    StoredEndpoint stored = {};
    if (!_initialized || !_storage.exists(STORAGE_KEY) ||
        !_storage.getBytes(STORAGE_KEY, &stored, sizeof(stored)) ||
        stored.address[MAX_ADDRESS_LENGTH] != '\0' ||
        stored.path[MAX_PATH_LENGTH] != '\0') {
        return {};
    }

    GatewayEndpoint endpoint;
    endpoint.address = stored.address;
    endpoint.port = stored.port;
    endpoint.path = stored.path;
    endpoint.protocolVersion = stored.protocolVersion;
    return endpoint.isValid() ? endpoint : GatewayEndpoint{};
}

bool GatewayEndpointStore::save(const GatewayEndpoint& endpoint)
{
    if (!_initialized || !endpoint.isValid() ||
        endpoint.address.length() > MAX_ADDRESS_LENGTH ||
        endpoint.path.length() > MAX_PATH_LENGTH) {
        return false;
    }

    const GatewayEndpoint existing = load();
    if (existing.isValid() &&
        existing.address == endpoint.address &&
        existing.port == endpoint.port &&
        existing.path == endpoint.path &&
        existing.protocolVersion == endpoint.protocolVersion) {
        LOG(DEBUG, "Storage", "GatewayEndpointStore: cache unchanged.");
        return true;
    }

    StoredEndpoint stored = {};
    endpoint.address.toCharArray(stored.address, sizeof(stored.address));
    stored.port = endpoint.port;
    endpoint.path.toCharArray(stored.path, sizeof(stored.path));
    stored.protocolVersion = endpoint.protocolVersion;
    const bool saved = _storage.setBytes(STORAGE_KEY, &stored, sizeof(stored));
    if (saved) LOG(INFO, "Storage", "GatewayEndpointStore: cache updated.");
    else LOG(ERROR, "Storage", "GatewayEndpointStore: cache update failed.");
    return saved;
}
