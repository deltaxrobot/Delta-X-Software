#pragma once
#include "arduino.h"
class HardwareSerial {
public:
  std::string last;
  void println(const char* text) { last = text; }
  void println(const String& text) { last = text.s; }
  template <typename T> void print(T) {}
  template <typename T> void println(T) {}
};
