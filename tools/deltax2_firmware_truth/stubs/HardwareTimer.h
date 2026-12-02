// libmaple HardwareTimer with the ARPE preload behaviour set by timer_default_config().
#pragma once
#include <cstdint>
typedef void (*voidFuncPtr)(void);
enum timer_mode { TIMER_DISABLED, TIMER_PWM, TIMER_OUTPUTCOMPARE };
enum { TIMER_CH1 = 1, TIMER_CH2, TIMER_CH3, TIMER_CH4 };
class HardwareTimer {
public:
  // timer_default_config: PSC = 1, ARR = 0xFFFF, then EGR UG loads the shadows.
  uint32_t pscPreload = 1, arrPreload = 0xFFFF;
  uint32_t pscActive = 1, arrActive = 0xFFFF;
  bool running = false;
  voidFuncPtr handler = nullptr;
  uint16_t setPeriod(uint32_t microseconds);
  void setPrescaleFactor(uint32_t factor) { pscPreload = (uint16_t)(factor - 1); }
  void setOverflow(uint16_t val) { arrPreload = val; }
  void setMode(int, timer_mode) {}
  void setCompare(int, uint16_t) {}
  void pause() { running = false; }
  void resume() { running = true; }
  void attachInterrupt(int, voidFuncPtr h) { handler = h; }
  // Update event: shadow registers take the preload values.
  void update() { pscActive = pscPreload; arrActive = arrPreload; }
  double activePeriodUs() const { return (arrActive + 1.0) * (pscActive + 1.0) / 72.0; }
};
extern HardwareTimer Timer3, Timer4;
