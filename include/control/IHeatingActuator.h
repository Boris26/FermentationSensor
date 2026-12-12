#pragma once

class IHeatingActuator {
public:
    virtual ~IHeatingActuator() = default;
    virtual void setHeating(bool enabled) = 0;
};
