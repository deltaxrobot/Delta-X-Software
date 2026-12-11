# Delta X 2 move timing

`include/DeltaX2MotionModel.h` predicts how long a Delta X 2 needs for a
straight move, and when its `Ok` reply arrives. It replays the firmware's own
planner and step interrupt instead of approximating a velocity profile. The
`Robot` device uses it for `G01 ... SYNC` on the Delta X 2 model.

## Firmware baseline

| Item | Value |
|---|---|
| Repository / branch | `Delta_Firmware`, branch `deltax2` |
| Commit | `d1ba107` ("Find move time X 2") |
| MCU / core | STM32F103RC at 72 MHz, Arduino_STM32 "maple" core |
| Geometry | `DELTA_X_PULY_S` (rf 120, re 340.5, f 290, e 106.7 mm, 9600 steps/rev) |
| Step interrupt | `INTERRUPT_CYCLE_MIN` 150 us, cubic `SmoothStep` ramp |

Re-check the model with `tools/deltax2_firmware_truth/run.sh` whenever the
firmware branch changes.

## What the firmware does with a move

- **Only `F` belongs to the move.** On `G0`/`G1`, `F` sets the speed (mm/s,
  clamped to 900). Acceleration comes from `M204 A` (default 7000, max 30000),
  the begin/end speed from `M205 S` (default 40). `A`, `E` and `J` on a move line
  are ignored. `S` on a `G1` line runs `M03 S` and makes the firmware reply `Ok`
  immediately.
- **Segments.** The line is cut into `floor(d / 20 mm)` segments (`M361 P`).
  Each segment lasts `max(round(t / 150 us), largest motor step count)`
  interrupts, because a motor takes at most one step per interrupt. Steep moves,
  mostly in Z, are stretched by this: 140 mm straight down at F900 takes 314 ms,
  not the 202 ms the distance alone suggests.
- **Ramp.** The interrupt period starts at `F * 150 / S` us and follows
  `SmoothStep` for `(F - S) / A` seconds, accelerating until half of the
  interrupts and decelerating near the end. The ramp is defined in time, so a
  higher `F` also starts more gently: 61.6 mm takes 221.8 ms at F600 and
  282.9 ms at F900, while 240 mm is fastest at F900.
- **Early `Ok`.** The firmware prints `Ok` when it raises `AlmostDone`, about
  50 ms before the move ends. Moves shorter than that reply after the first or
  second interrupt. `M504 E0` moves the reply to the end of the move. Because of
  this, the next line is normally queued and starts the moment the timer
  finishes the current move.
- **Timer.** `HardwareTimer::setPeriod()` truncates to whole microseconds and
  the timer uses auto-reload preload, so each period takes effect one
  interrupt later. The first interval of a move is the period left loaded by
  the previous move (6000 us after `G28`).
- Targets shorter than 0.2 mm do not move. Targets outside the work area or
  joint range are rejected with `Unknown:` and change nothing.

## API

```cpp
using namespace Delta::Motion::X2;

FirmwareModel model;                 // power-on state
model.applyLine("G28");
model.applyLine("M204 A7000");
model.applyLine("M205 S40");
MoveTiming t = model.applyLine("G01 X0 Y100 Z-400 F600");
// t.lastStepUs: Stepper::Run() -> last step pulse (arrival)
// t.motionUs:   Stepper::Run() -> final interrupt (firmware Done)
// t.okUs:       Stepper::Run() -> interrupt that makes the firmware print Ok
MoveTiming next = model.previewLine("G01 X50 Y20 Z-380");  // no state change
```

`applyLine` parses a line exactly like the firmware (`G0/G1/G28/G90/G91`,
`M204/M205/M206/M360/M361/M400-M403/M504`). Arcs and Bezier curves update the
position but are not timed. `FirmwareModel::estimateDistanceUs()` is a
distance-only fallback that ignores the step limit.

## How `SYNC` uses it

For the Delta X 2 model, `Robot` feeds every line it sends into a
`FirmwareModel`, and keeps the host time at which the queued motion should end.
A `G01 ... SYNC` target is then solved so that the robot, sent to
`object + v * t`, arrives after `t`, where

```text
t = max(UART transfer of the line, rest of the queued move) + lastStepUs
```

The rewritten line keeps the original `W` and `F`; the firmware uses that `F`
for the move, so the prediction uses it too. XYZ is sent with four decimal
places so dropping trailing zeros cannot change the predicted UART time
between adjacent candidates. Each trial uses the same queue
snapshot. If trial times straddle the solution, the search refines that interval
instead of alternating between firmware timer steps. It retains the evaluated
target with the smallest timing error, including when timer quantization makes
an exact solution impossible. The search stops after at most 64 refinement
steps or if the predicted target leaves the reachable cell.

## Accuracy and limits

The firmware truth harness compiles the firmware's `Planner`, `Motion`,
`Stepper`, `DeltaKinematics` and `Tool` sources on the host and compares them
with the model. Across 600,000 random commands (about 300,000 moves, 40% of them
stretched by the step limit) the interrupt counts, `Ok` interrupt and all times
matched exactly. `tests/motion_time` replays a recorded timeline from that
harness.

The previous estimator, given the correct `F`, `M204` and `M205`, was off by
2.3 ms at the median, 64 ms at the 95th percentile and up to 243 ms against the
real arrival time, and 48 ms on average against the `Ok` reply. At 200 mm/s,
64 ms is about 13 mm.

Not included, and still to be measured on a robot: USB-serial latency, the
MCU's planning time between receiving a line and starting it (inverse kinematics
for every segment in software floating point), and interrupt execution time.
The model also assumes the firmware settings it has seen: after a power cycle
of the robot only, send `G28`, `M204` and `M205` again so both sides agree.
