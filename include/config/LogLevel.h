#pragma once

#include <cstdint>
#include <cstring>
#include <initializer_list>

enum class LogLevel : uint8_t { DEBUG, INFO, WARN, ERROR };

inline const char* logLevelName(LogLevel level)
{
    switch (level) {
        case LogLevel::DEBUG: return "DEBUG";
        case LogLevel::INFO: return "INFO";
        case LogLevel::WARN: return "WARN";
        case LogLevel::ERROR: return "ERROR";
    }
    return "";
}

inline bool parseLogLevel(const char* name, LogLevel& level)
{
    for (const auto candidate : {LogLevel::DEBUG, LogLevel::INFO, LogLevel::WARN, LogLevel::ERROR}) {
        if (std::strcmp(name, logLevelName(candidate)) == 0) {
            level = candidate;
            return true;
        }
    }
    return false;
}
