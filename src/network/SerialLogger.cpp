#include "network/SerialLogger.h"
#include "network/RemoteLogger.h"
#undef Serial

SerialLoggerOutput SerialLoggerOutputInstance;

void SerialLoggerOutput::begin(RemoteLogger* logger)
{
    _logger = logger;
    _hardware = &OriginalSerialOutput();
}

void SerialLoggerOutput::begin(unsigned long baud)
{
    Serial.begin(baud);
}

size_t SerialLoggerOutput::write(uint8_t byte)
{
    if (_hardware) _hardware->write(byte);

    if (byte == '\n') {
        flushLine(true);
        return 1;
    }
    if (byte == '\r') return 1;
    if (_line.length() < 480) _line += static_cast<char>(byte);
    return 1;
}

size_t SerialLoggerOutput::write(const uint8_t* buffer, size_t size)
{
    if (buffer == nullptr) return 0;
    for (size_t i = 0; i < size; ++i) write(buffer[i]);
    return size;
}

void SerialLoggerOutput::flushLine(bool force)
{
    if (!force && _line.isEmpty()) return;
    String line = _line;
    _line = "";
    if (!line.length() || _logger == nullptr) return;

    String lower = line;
    lower.toLowerCase();

    if (lower.indexOf("password") >= 0 || lower.indexOf("ssid") >= 0 ||
        lower.indexOf("credential") >= 0 || lower.indexOf("token") >= 0 ||
        lower.indexOf("secret") >= 0 || lower.indexOf("bearer") >= 0) {
        _logger->debugSerialLine("Serial", "[REDACTED_SENSITIVE_SERIAL_LINE]");
        return;
    }

    if (lower.indexOf("critical") >= 0 || lower.indexOf("fatal") >= 0 ||
        lower.indexOf("panic") >= 0) {
        _logger->critical("Serial", line.c_str());
        return;
    }
    if (lower.indexOf("warning") >= 0 || lower.indexOf("warn") >= 0) {
        _logger->warning("Serial", line.c_str());
        return;
    }
    if (lower.indexOf("failed") >= 0 || lower.indexOf("failure") >= 0 ||
        lower.indexOf("error") >= 0 || lower.indexOf("invalid") >= 0 ||
        lower.indexOf("timeout") >= 0 || lower.indexOf("timed out") >= 0 ||
        lower.indexOf("unable") >= 0 || lower.indexOf("disconnected") >= 0 ||
        lower.indexOf("lost") >= 0 || lower.indexOf("corrupt") >= 0 ||
        lower.indexOf("overflow") >= 0 || lower.indexOf("not ready") >= 0) {
        _logger->error("Serial", line.c_str());
        return;
    }

    if (lower.indexOf("reconnect") >= 0 || lower.indexOf("connect_attempt") >= 0 ||
        lower.indexOf("connect attempt") >= 0 || lower.indexOf("connected") >= 0 ||
        lower.indexOf("initialized") >= 0 || lower.indexOf("initialization") >= 0 ||
        lower.indexOf("ready") >= 0 || lower.indexOf("discovery") >= 0 ||
        lower.indexOf("gateway") >= 0 || lower.indexOf("socket") >= 0 ||
        lower.indexOf("mdns") >= 0 || lower.indexOf("configuration") >= 0 ||
        lower.indexOf("sensor") >= 0 || lower.indexOf("found") >= 0) {
        _logger->info("Serial", line.c_str());
        return;
    }

    _logger->debugSerialLine("Serial", line.c_str());
}

int SerialLoggerOutput::available()
{
    return _hardware ? _hardware->available() : 0;
}

int SerialLoggerOutput::read()
{
    return _hardware ? _hardware->read() : -1;
}

void SerialLoggerOutput::flush()
{
    if (_hardware) _hardware->flush();
}

SerialLoggerOutput::operator bool() const
{
    return _hardware != nullptr;
}
