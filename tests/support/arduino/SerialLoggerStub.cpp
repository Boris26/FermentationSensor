#include "network/SerialLogger.h"
#undef Serial

// Keep the real Print/Stream inheritance and Serial facade visible in host tests;
// forwarding only the writes avoids linking remote network logging into them.
SerialLoggerOutput SerialLoggerOutputInstance;
void SerialLoggerOutput::begin(RemoteLogger*) {}
void SerialLoggerOutput::begin(unsigned long) {}
int SerialLoggerOutput::available() { return Serial.available(); }
int SerialLoggerOutput::read() { return Serial.read(); }
void SerialLoggerOutput::flush() { Serial.flush(); }
size_t SerialLoggerOutput::write(uint8_t byte) { return Serial.write(byte); }
size_t SerialLoggerOutput::write(const uint8_t* bytes, size_t count) { return Serial.write(bytes, count); }
SerialLoggerOutput::operator bool() const { return true; }
