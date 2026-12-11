// Host stub of the Arduino_STM32 (maple) core surface used by the motion files.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cstddef>
#include <string>
#include <algorithm>
typedef uint8_t uint8;
typedef uint16_t uint16;
typedef uint32_t uint32;
typedef uint8_t byte;
using std::size_t;
#define PI          3.1415926535897932384626433832795
#define HALF_PI     1.5707963267948966192313216916398
#define TWO_PI      6.283185307179586476925286766559
#define DEG_TO_RAD  0.017453292519943295769236907684886
#define RAD_TO_DEG 57.295779513082320876798154814105
enum { LOW = 0, HIGH = 1 };
enum { OUTPUT = 0, INPUT = 1 };
enum {
  PA0, PA1, PA2, PA3, PA4, PA5, PA6, PA7, PA8, PA9, PA10, PA11, PA12, PA13, PA14, PA15,
  PB0, PB1, PB2, PB3, PB4, PB5, PB6, PB7, PB8, PB9, PB10, PB11, PB12, PB13, PB14, PB15,
  PC0, PC1, PC2, PC3, PC4, PC5, PC6, PC7, PC8, PC9, PC10, PC11, PC12, PC13, PC14, PC15
};
void pinMode(int pin, int mode);
int analogRead(int pin);
uint32_t millis();
class String {
public:
  std::string s;
  String() {}
  String(const char* c) : s(c) {}
  String& operator=(const char* c) { s = c; return *this; }
};
class Print {
public:
  template <typename T> void print(T) {}
  template <typename T> void println(T) {}
};
