#pragma once

#include "config/LogLevel.h"
#include <cstddef>
#include <cstdio>

namespace Log {
// Includes the largest accepted WebSocket frame (256 bytes) and its prefix.
constexpr size_t MESSAGE_CAPACITY = 384;
using Sink = void (*)(void*, LogLevel, const char*, const char*);

struct Output {
    Sink sink = nullptr;
    void* context = nullptr;
    LogLevel minimum = LogLevel::INFO;
};

inline Output& output()
{
    static Output instance;
    return instance;
}

inline void setMinimum(LogLevel minimum) { output().minimum = minimum; }
inline bool enabled(LogLevel level) { return output().sink && level >= output().minimum; }

// Called on the application loop. Network callbacks only record event state.
inline void publish(LogLevel level, const char* component, const char* message)
{
    output().sink(output().context, level, component, message);
}

inline void format(LogLevel level, const char* component, const char* message)
{
    publish(level, component, message);
}

template <typename... Args>
void format(LogLevel level, const char* component, const char* pattern, Args... args)
{
    char message[MESSAGE_CAPACITY];
    std::snprintf(message, sizeof(message), pattern, args...);
    publish(level, component, message);
}
}

#define LOG(level, component, ...) \
    do { \
        if (Log::enabled(LogLevel::level)) Log::format(LogLevel::level, component, __VA_ARGS__); \
    } while (false)
