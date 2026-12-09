#pragma once

#ifdef __cplusplus
#include <Arduino.h>

class RemoteLogger;

class SerialLoggerOutput : public Print {
public:
    void begin(RemoteLogger* logger);
    void begin(unsigned long baud);
    int available();
    int read();
    void flush();

    virtual size_t write(uint8_t byte) override;
    virtual size_t write(const uint8_t* buffer, size_t size) override;

    using Print::print;
    using Print::println;

    explicit operator bool() const;

private:
    RemoteLogger* _logger = nullptr;
    Stream* _hardware = nullptr;
    String _line;

    void flushLine(bool force = false);
};

extern SerialLoggerOutput SerialLoggerOutputInstance;

inline Stream& OriginalSerialOutput() {
    return ::Serial;
}

#define Serial SerialLoggerOutputInstance
#endif
