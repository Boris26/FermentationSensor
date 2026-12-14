#pragma once
#include <cstdint>
namespace WifiPolicy {
constexpr uint32_t OptimizeMs=900000, WeakCheckMs=60000, FallbackCheckMs=60000;
constexpr uint32_t CooldownMs=300000, ConnectTimeoutMs=10000, SettleMs=500;
constexpr uint32_t RetryMs=1500, FailureTtlMs=600000, RssiLogMs=30000;
constexpr int32_t WeakRssi=-70, ImprovementDb=10;

// RSSI controls search frequency, never permission to improve a healthy link.
// All timer arithmetic is explicitly 32-bit, matching ESP32 millis() rollover.
constexpr uint32_t searchInterval(int32_t rssi, bool afterFallback) {
    return afterFallback ? FallbackCheckMs : (rssi <= WeakRssi ? WeakCheckMs : OptimizeMs);
}
constexpr bool searchDue(uint32_t now, uint32_t lastCheck, int32_t rssi, bool afterFallback) {
    return uint32_t(now - lastCheck) >= searchInterval(rssi, afterFallback);
}
constexpr bool switchAllowed(uint32_t now, uint32_t lastAttempt, bool cooldownActive,
                             int32_t currentRssi, int32_t candidateRssi) {
    return candidateRssi - currentRssi >= ImprovementDb &&
        (!cooldownActive || uint32_t(now - lastAttempt) >= CooldownMs);
}
}
