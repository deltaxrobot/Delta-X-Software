# Delta X 2 firmware truth harness

Checks that `include/DeltaX2MotionModel.h` reproduces the Delta X 2 firmware's
move timing exactly, and regenerates the golden timeline used by
`tests/motion_time`.

The harness compiles the firmware's own `Planner`, `Motion`, `Stepper`,
`DeltaKinematics` and `Tool` sources (branch `deltax2` of the `Delta_Firmware`
repository) on the host. Only hardware-facing headers are replaced by the files
in `stubs/`:

- `HardwareTimer.h` follows the Arduino_STM32 maple core: `setPeriod()` takes
  whole microseconds, computes prescaler/reload at 72 MHz, and the timer runs
  with auto-reload preload (`TIMER_CR1_ARPE` in `timer_default_config()`), so a
  period written in one interrupt applies after the next update event.
- Pins, servos, endstops (homing finishes after a fixed number of checks) and
  serial output are inert.

For every random command it runs the firmware code and the model side by side
and compares interrupt counts, the interrupt that prints `Ok`, the `Ok` time,
the last step pulse, the end of motion and the timer period left loaded.
Targets whose inverse kinematics fail are skipped: the firmware ignores that
result and continues with undefined joint angles.

```bash
tools/deltax2_firmware_truth/run.sh ~/Developer/Delta_Firmware            # 4 x 50000 commands
tools/deltax2_firmware_truth/run.sh ~/Developer/Delta_Firmware 20000 7 8  # custom size/seeds
GOLDEN=1 tools/deltax2_firmware_truth/run.sh ~/Developer/Delta_Firmware   # rewrite the golden file
```

Rerun it whenever the `deltax2` firmware branch changes. The model and the
golden file describe firmware commit `d1ba107`.

Not covered (needs measurement on a robot): USB/serial latency, the MCU's own
planning time before `Stepper::Run()`, and interrupt execution time.
