#pragma once
#include "arduino.h"
#include "config.h"
#include "enum.h"
#include "pin.h"
#include "fastio.h"
class EndStopsClass {
public:
  int calls = 0;
  void init() {}
  void UpdateStates() {}
  bool HomingCheck() { return (++calls % 37) == 0; }
  void ReportStates() {}
  bool States(AXIS) { return false; }
  void ClearEndstopState() {}
};
extern EndStopsClass EndStops;
