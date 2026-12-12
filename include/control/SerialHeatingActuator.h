#pragma once

#include "control/IHeatingActuator.h"

class SerialHeatingActuator : public IHeatingActuator {
public:
    void begin();
    void setHeating(bool enabled) override;

private:
    bool _initialized = false;
    bool _heating = false;
};
