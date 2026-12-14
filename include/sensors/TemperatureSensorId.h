#pragma once

#include <Arduino.h>

struct TemperatureSensorId
{
    static constexpr size_t SIZE = 8;

    uint8_t bytes[SIZE] = {};

    bool isPresent() const
    {
        for (size_t i = 0; i < SIZE; ++i) {
            if (bytes[i] != 0) {
                return true;
            }
        }

        return false;
    }

    bool isValid() const
    {
        if (bytes[0] != 0x28) return false;
        uint8_t crc = 0;
        for (size_t i = 0; i < SIZE - 1; ++i) {
            uint8_t value = bytes[i];
            for (uint8_t bit = 0; bit < 8; ++bit) {
                const bool mix = (crc ^ value) & 1;
                crc >>= 1;
                if (mix) crc ^= 0x8c;
                value >>= 1;
            }
        }
        return crc == bytes[SIZE - 1];
    }

    bool equals(const TemperatureSensorId& other) const
    {
        for (size_t i = 0; i < SIZE; ++i) {
            if (bytes[i] != other.bytes[i]) {
                return false;
            }
        }

        return true;
    }
};
