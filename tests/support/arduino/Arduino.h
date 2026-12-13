#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
using String = std::string;

// Host-side Arduino output contract used by production SerialLogger.h.
class Print {
public:
    virtual ~Print() = default;
    virtual size_t write(uint8_t byte) = 0;
    virtual size_t write(const uint8_t* bytes, size_t count) {
        size_t written = 0;
        while (written < count && write(bytes[written])) ++written;
        return written;
    }
    size_t print(const char* text) {
        size_t count = 0;
        while (*text) { count += write(static_cast<uint8_t>(*text)); ++text; }
        return count;
    }
    size_t println(const char* text) { return print(text) + write('\n'); }
};
class Stream : public Print {
public:
    virtual int available() { return 0; }
    virtual int read() { return -1; }
    virtual void flush() {}
};
class HostSerial : public Stream {
public:
    std::string output;
    using Print::write;
    size_t write(uint8_t byte) override { output += static_cast<char>(byte); return 1; }
};
extern HostSerial Serial;
