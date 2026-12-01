# Robot motion time for a conveyor intercept

This study covers one linear pick move with a known start pose and an empty motion queue. It distinguishes the controller's planned move duration, the time its output spends issuing steps, and the time the tool physically reaches the part. The numerical results below are offline calculations. No controller was connected or flashed for this study.

## Firmware identification

| Profile | Source revision inspected | Identification detail |
| --- | --- | --- |
| Delta X 1 | `deltaxrobot/Delta-X-Firmware`, master, `ed8ecf1` | The manufacturer's X1 source download points to this repository. The download page labels the release 0.9.1. A checkout of master does not establish the identity of an installed HEX. |
| Delta X 2 | `VanThanBK/Delta_Firmware`, deltax2, `d1ba107` | Standard X2 STM32 timer planner. The repository also has X2 Plus and X3 branches with different planners. |
| Delta X S V4 | `VanThanBK/deltaxs`, deltax_s_v4, `e177f13` | The build configuration reports V0.96 and DELTA_XS_V4_D800. |
| Delta X S V5 branch | `VanThanBK/deltaxs`, deltax_s_v5, `16105fb` | The configuration reports V0.97 and still contains the model string DELTA_XS_V4_D800. Verify the build as well as the model string. |
| Delta X S V6 | `VanThanBK/deltaxs`, deltaxs_offical_v6_stable, `6d2de4b` | This build reports V1.0.0 and DELTA_XS_V6_D800. The active payload and W limits can change the planned time. |

The older `VanThanBK/DeltaXSFirmware` master at `727a949` has a timer-based velocity update in its stepper interrupt. Its source tree also contains an S-curve header. The active call path identifies which timing algorithm a build actually executes. [Legacy stepper](https://github.com/VanThanBK/DeltaXSFirmware/blob/727a949f02d78db9ba03ac7ee4ba582f8ec990d0/DeltaXS_Firmware/Stepper.cpp#L554) · [Manufacturer's release index](https://www.deltaxrobot.com/p/download.html)

## Delta X 1 and Delta X 2

Both planners divide the XYZ line of length D into `max(1, floor(D / segmentLength))` equal segments. Calculate inverse kinematics at the segment endpoints. Convert joint-angle changes to step counts using that build's rounding and carried step error. For a segment of length d, feed F in mm/s and minimum timer period P in microseconds, its planned interrupt count is

```
Nsegment = max(round(d / F * 1e6 / P), steps1, steps2, steps3)
Nplan = sum(Nsegment)
```

For the reviewed builds the configured segment lengths are 12 mm and 20 mm, respectively. Feed, acceleration, begin/end speed and active geometry must match the controller. A change in direction or working height can change the integer step counts even for equal distances. For X2 the XYZ interpolator skips distances below 0.2 mm. [X1 motion](https://github.com/deltaxrobot/Delta-X-Firmware/blob/ed8ecf1e7bb21a80eb7fd599eab3b68dd3b040eb/Delta_Firmware/Motion.cpp#L202) · [X2 motion](https://github.com/VanThanBK/Delta_Firmware/blob/d1ba10710ac5ab196a174d6f7a238b4ea15cea5f/Delta_Firmware/Motion.cpp#L311)

**X1.** Use P = 170 microseconds and one begin/end speed B. The first period is `P0 = max(P, F × P / B)`. With F > B, set ramp time R = (F − B) / A in seconds. The planner limits the acceleration interval to the smaller of half the planned interrupts (integer division) and round(R × 1e6 / P). The stepper reduces its period linearly with accumulated ramp time, clamps at P, and uses the last acceleration counter to schedule deceleration. Accumulate the **current** period before updating the period for the next interrupt. Replay the three pulse accumulators for each segment. X1 advances to the next segment as soon as its three remaining step counts reach zero, which can shorten a segment. For timer-register precision include AVR Timer5 compare rounding and prescaler switching. [Planner](https://github.com/deltaxrobot/Delta-X-Firmware/blob/ed8ecf1e7bb21a80eb7fd599eab3b68dd3b040eb/Delta_Firmware/Planner.cpp#L75) · [Stepper and segment transition](https://github.com/deltaxrobot/Delta-X-Firmware/blob/ed8ecf1e7bb21a80eb7fd599eab3b68dd3b040eb/Delta_Firmware/Stepper.cpp#L195)

**X2.** Use P = 150 microseconds with the same definition of P0. This build selects cubic smoothstep. For normalized ramp time u, the next period is `P0 − (P0 − P) × u² × (3 − 2u)`. Advance the ramp timer by the current period during acceleration, and subtract it during deceleration. The implementation uses half the planned interrupt count and the recorded last acceleration interrupt to select the ramps. Preserve its deceleration boundary, including the two-interrupt offset. Each segment runs until its planned interrupt count is reached. Sum the periods and divide by 1e6 for seconds. The AlmostDone notification can precede the last step. [Planner](https://github.com/VanThanBK/Delta_Firmware/blob/d1ba10710ac5ab196a174d6f7a238b4ea15cea5f/Delta_Firmware/Planner.cpp#L62) · [Stepper](https://github.com/VanThanBK/Delta_Firmware/blob/d1ba10710ac5ab196a174d6f7a238b4ea15cea5f/Delta_Firmware/Stepper.cpp#L198)

## Delta X S

The reviewed V4, V5 and V6 branches run a seven-phase jerk-limited interpolator. Use the effective XYZ feed F, acceleration A, jerk J, and distinct entry and exit speeds S and E. For each candidate peak velocity, the rise from S and the fall to E have separate durations. For a speed change dv, each jerk ramp lasts sqrt(dv/J) when dv ≤ A²/J. Otherwise its duration is A/J and the constant-acceleration phase lasts dv/A − A/J. The firmware integrates the phases, searches for a peak that fits the distance, then inserts the constant-velocity portion. For parity retain that revision's stopping tolerances and numeric types. Calling the firmware interpolator's setters, setTarget(D) and start() gives the XYZ time in seconds in t_target. [V4 interpolator](https://github.com/VanThanBK/deltaxs/blob/e177f1343872278e10b08363622a6f9858f728fc/deltaxs/ScurveInterpolator.h#L94) · [V5 planner](https://github.com/VanThanBK/deltaxs/blob/16105fb0fccf405f59a91218389ceadde444a103/deltaxs/Planner.cpp)

For coordinated moves, run the planner's branch for each active auxiliary axis. It distinguishes axes that follow the path from axes needing their own profile. An independent axis can determine the finish time. On the reviewed V6, W can also reduce the allowed XYZ feed, acceleration, jerk and boundary speeds to respect rotation and step-rate limits. Apply the active payload limits first. For a pick that rotates a spoon, pass the required W travel into the prediction. [V6 coordinated planner](https://github.com/VanThanBK/deltaxs/blob/6d2de4b09b02af619587bf9449cf1eb84c7b32d0/deltaxs/Planner.cpp#L781) · [W limit calculation](https://github.com/VanThanBK/deltaxs/blob/6d2de4b09b02af619587bf9449cf1eb84c7b32d0/deltaxs/Planner.cpp#L955)

## Offline reference moves

Each row uses an independent XYZ-only move from (−D/2, 0, −300) to (+D/2, 0, −300) in mm. F = 400 mm/s, A = 4000 mm/s², B = 40 mm/s for X1/X2. For XS, S = E = 40 mm/s and J = 100000 mm/s³, with those values effective after limits. X1/X2 use the selected PULY_S geometry, 9600 steps/revolution and zero initial rounding residual. Values are rounded to 0.1 ms.

| Distance | X1 | X2 | XS V4 / V5 / V6 |
| --- | ---: | ---: | ---: |
| 20 mm | 176.9 ms | 172.2 ms | 163.3 ms |
| 100 mm | 357.7 ms | 375.5 ms | 367.0 ms |

An independent 145° W move at F600, A8000 and J420000 takes 269.940 ms in the V4 interpolator with its default 300°/s boundary speeds, and 309.623 ms in V5/V6 with their 100°/s boundary speeds. Both values are regression fixtures.

The host calculation exercised the pinned inverse-kinematics, step-rounding and interrupt period update expressions for X1/X2, and compiled the interpolator from each XS branch. For 100 mm, X1 planned 1472 interrupts and finished the segments in 1456. X2 executed 1665. These sums use the requested timer periods, before timer-register quantization, transport, queueing, tool response or mechanical lag. The calculation does not measure pick accuracy on hardware.

## Applying the result to a moving pick

Use one time origin and one encoder coordinate frame. From the image exposure to the planning instant, update the target using measured encoder displacement. From that instant onward, predict belt travel only over the future interval. If the robot starts after queued moves, use its predicted pose at that start. Solve for contact time using the actual commanded approach and descent, including any requested joint rotation.

```
robot arrival(t) = queue and dispatch delay + motion time to the predicted contact pose at t
find a reachable t such that robot arrival(t) = t
```

Gate on the remaining position error in mm and the pick window. A dwell or vacuum build-up that occurs while tracking after contact extends the tracking interval. Add tool latency to the contact prediction only if that physical event defines the intercept. At 300 mm/s, a 10 ms timing error contributes 3 mm along the belt.

The desktop driver and 3D workcell use the same linear XYZ/W planner. The driver emits the calculated endpoint and W as an ordinary move. The simulator samples the planned trajectory until each axis finishes. The belt advances on its own clock, including the interval after the robot stops and before the gripper closes. At closure the scene measures horizontal separation from the part before attaching it. A pickup requires horizontal separation at most 6 mm and vertical separation at most 3 mm. The integration test uses a stricter 3 mm horizontal threshold. [Motion planner](../src/FirmwareMotion.cpp) · [Robot driver](../src/device/robot.cpp) · [3D workcell](../src/WorkcellScene.cpp)

Choose **Delta X S V4** for the V4 defaults, **Delta X S** for V5 and **Delta X S V6** for the V6 D800 profile. On a hardware cell the active firmware, geometry and axis configuration must match the selected profile. The X1/X2 models use PULY_S geometry, zero initial step-rounding residual per move and requested interrupt periods. Their servo W target is in whole degrees. The model uses the X1 nominal 300°/s servo rate and assumes the same rate on X2. Servo speed under load and the servo's physical angle require measurement. A moving pick is refused when a legacy servo would still be turning at XYZ arrival. On XS V6, the planner follows tool-mass and W settings sent through the app. Values previously stored in controller memory must also be supplied or verified. The estimator covers one linear XYZ/W move from a known pose at a constant belt velocity. Simultaneous changes in U or V require additional axis timing.

**Run the example.** Open **Operate → Examples → Moving pick · W**, connect robot0, conveyor0 and encoder0, start Camera 1, and run **Moving pick** in Program. The supplied G-Script claims a detected part, refreshes its position from the encoder, moves to its predicted contact position at W45, verifies the virtual grip, and lifts 42 mm while turning to W90. The belt runs continuously at 35 mm/s. Camera calibration in this example is valid for its starter geometry. Recalibrate if you change the camera or either mount. [Example G-Script](../script-example/conveyor-w-pick.gcode)

To establish the actual error, compare predicted and observed contact times by direction, start pose, short/long stroke, tool mass and rotation. On the reviewed XS V6 build, M411 S1 enables per-move telemetry and M411 S0 disables it. The report separates receive, start, last, done and acknowledgement timestamps from planned duration and stretched frame count. Use controller timestamp differences on the same clock. A camera or independent physical sensor is needed to measure mechanical tool arrival. [V6 timing report](https://github.com/VanThanBK/deltaxs/blob/6d2de4b09b02af619587bf9449cf1eb84c7b32d0/deltaxs/Control.cpp#L883)
