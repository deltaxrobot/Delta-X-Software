#pragma once
#include "arduino.h"
#include "config.h"
#include "pin.h"
class TemperatureClass {
public:
  bool IsWait = false;
  float CurrentTemperature = 0;
  bool WaitForHotendTemperature() { return true; }
};
extern TemperatureClass Temperature;
