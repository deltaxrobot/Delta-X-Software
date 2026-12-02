#pragma once
#include "arduino.h"
#include "config.h"
#include "enum.h"
#include "pin.h"
class MultiServoClass {
public:
  void init() {}
  void AddAngle(AXIS, uint8_t) {}
  void AddAxis4Angle(uint8_t) {}
  void AddGrippAngle(uint8_t) {}
  void Running() {}
  void Axis4Running() {}
  void GripperRunning() {}
};
extern MultiServoClass MultiServo;
