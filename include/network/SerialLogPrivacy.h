#pragma once
#include <cctype>
#include <cstring>

namespace SerialLogPrivacy {
inline bool contains(const char* line, const char* word, bool wordBoundary = false) {
    for (const char* start = line; *start; ++start) {
        if (wordBoundary && start != line && (std::isalnum(static_cast<unsigned char>(start[-1])) || start[-1] == '_')) continue;
        const char* a = start; const char* b = word;
        while (*a && *b && std::tolower(static_cast<unsigned char>(*a)) == *b) { ++a; ++b; }
        if (!*b && (!wordBoundary || !(std::isalnum(static_cast<unsigned char>(*a)) || *a == '_'))) return true;
    }
    return false;
}
inline bool ssidField(const char* line) {
    for (const char* start=line; *start; ++start) {
        if (start!=line && std::tolower(static_cast<unsigned char>(start[-1]))=='b') continue;
        const char* a=start; const char* b="ssid";
        while (*a && *b && std::tolower(static_cast<unsigned char>(*a))==*b) { ++a; ++b; }
        if (!*b) return true;
    }
    return false;
}
inline bool sensitive(const char* line) {
    // SSID is private; BSSID/target_bssid/actual_bssid are useful non-secret diagnostics.
    return ssidField(line) || contains(line, "password") ||
        contains(line, "passphrase") || contains(line, "credential") ||
        contains(line, "token") || contains(line, "secret") || contains(line, "bearer") ||
        contains(line, "psk", true);
}
}
