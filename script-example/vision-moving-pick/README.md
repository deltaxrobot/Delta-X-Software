# Vision-Only Moving Conveyor Pick and Place

If a physical encoder is available, start with the
[Encoder Pick Check](../../docs/encoder-pick-check.md). It compares predicted
contact XY with later encoder measurements and never commands motion.

## Isolated test: pick from an existing tracking list

[track-list-pick-test.gcode](track-list-pick-test.gcode) starts after object creation. It neither captures images nor changes camera state. It tests `claimObject` → process the selected UID → `completeObject` → next UID with the current runtime.

1. Use a separate test project. Stop the belt and pause camera capture. In **Tracking Runtime Configuration**, select `tracking0`, set the object list to `PickTestParts` (without `#`), and use a **Virtual Encoder at 0 mm/s**, with automatic conveyor linking off. Set **Maximum camera age** to `120000` ms for this isolated test so manually injected objects remain eligible while you start the script. `PupdateTracking` refreshes the encoder age; it does not refresh the synthetic vision age. Do not apply the longer age to production tracking.
2. With `tracking0` selected, open **Add Test Object** and press **Add Random** three times. Each press adds a confirmed object directly to tracking and gives it a real UID. The app chooses XY in −200 to +200 mm; these are arbitrary software-test coordinates, not a taught robot workspace.
3. Run with `ListPick.RunRobot = 0`. The three UIDs should become `PICKED` and `ListPick.Completed` should be `3`. Nothing moves. A second run on the same list should complete `0`. To start a new batch, clear only the isolated test project (the UI's **Clear All** affects every tracking group in that project).
4. For physical pickup, clear the simulated batch and use **Add Object** with taught XY points and matching stationary parts. Start homed at the verified clearance height. Set the tested XY window, pick and drop positions, low feed, verified vacuum commands and a delay long enough for both grip and release before setting `ListPick.RunRobot = 1`. All parts must have the same top height. `PICKED` marks consumption of the test UID; observe the physical pickup and placement separately.

## Compact program for the current runtime

Use [delta-x2-compact-pick.gcode](delta-x2-compact-pick.gcode) with [delta-x2-compact-setup.gcode](delta-x2-compact-setup.gcode). It uses only existing commands. Tracking does the association and compensation from capture to the latest position snapshot. The recipe uses that position and adds only the measured lead from the snapshot to the next robot endpoint. It does not add image age again.

1. Use the camera calibration, part-top Z fit, clearance, drop and timing checks described below. Use `tracking0` with the object-list name `MovingParts`. Calibrate camera XY directly into robot-base millimetres.
2. **For this compact recipe, do not set the Virtual Encoder to zero.** Configure its positive speed from the measured XY belt speed, in mm/s. Set the tracking direction vector to `(Vx,Vy,0)` in the same robot coordinate frame, with Reverse Encoder and automatic conveyor linking off. Tracking normalizes the vector; keep its sign consistent with the measured direction. Virtual Encoder is a constant-speed model, not a physical measurement. Do not use this recipe while the belt is accelerating or coasting.
3. Fill the setup file and run it once in the same project. It writes `CP.*` recipe variables without moving the robot. Set `CP.Vx` and `CP.Vy` to match the tracking configuration. Start the belt with its own Run control, pause and drain camera preview, and open the compact pick file. Run it with `CP.Mode = 0` as shipped. Inspect `CP.X/Y/Z`, `CP.UID` and `CP.Result` in Variables. With zero lead, XY is the latest tracking position, not a predicted contact point.
4. After verifying the measurements, use mode `1` to check only the raised approach. Mode `2` rechecks the same UID before descending, does a timed pickup and places at the taught pose. It requires the geometry and stationary grip checks, and refuses a pick if calculated contact-to-clearance slip is too large. Start homed and at verified clearance. The recipe handles one part per Run with no competing robot or capture worker and does not claim ownership for multi-robot use. A timed cycle does not confirm pickup; observe the result before presenting another part. The belt is operated separately.

## Current runtime: one timed intercept

[delta-x2-moving-pick.gcode](delta-x2-moving-pick.gcode) is the diagnostic variant that applies the whole extrapolation in G-Script. It handles **one sample part and one attempt per Run**, with the conveyor running separately. It uses camera-observed XY and a **measured, manually entered** velocity vector; it does not estimate belt speed online. Mode 2 makes a single timed intercept, not a continuous synchronized follow.

1. **Set up the camera.** With the belt stopped, map the visible top surface of the sample part directly to robot-base XY (mm) using 4-Point Planar Homography. Verify independent points. In Tracking Runtime Configuration, use `tracking0`, the object list `MovingParts` (without `#`), and a **Virtual Encoder at 0 mm/s**, with automatic conveyor linking off. It provides the capture handshake without adding displacement. Keep the tracking monitor running. Verify preview produces one confirmed object with nonnegative `Tracking.0.LastCommittedFrameId`, then pause automatic capture and let outstanding frames finish. Use no other camera, tracking producer, or robot worker during this example.
2. **Measure and preview.** Measure a marked part's change in robot X and Y per second, or measure speed and use a taught travel direction. Enter `MP.Vx` and `MP.Vy` in the file. `MP.HoverLeadMs` and `MP.ContactLeadMs` describe the time **after the tracking result** to arrival or tool contact, respectively; include the applicable robot move and any overhead not already counted in the reported frame age. The script adds the available capture-to-commit/vision-age estimate once. This is an estimate, not a camera exposure timestamp. Open the file in G-Script, start the belt manually at its stable speed, and run mode `0`. It previews the contact lead when configured, otherwise the hover lead. Check `MP.Result`, `MP.SampleStatus`, `MP.ObservedX/Y`, `MP.FrameAgeMs`, `MP.NextX/Y/Z` and `MP.PredictionValid` in Variables. As shipped, zero speed/lead values mean observation only (`PredictionValid = 0`). Compare the predicted point with later camera observations before enabling motion.
3. **Verify clearance.** With the belt stopped, teach and verify the pick window, safe height, Z limit and feeds, and validate the full paths at low speed. Keep the robot's acceleration profile the same as when timing the approach and descent. For a tilted belt, fit the part-top height coefficients `MP.ZA`, `MP.ZB`, `MP.ZC`; for a level belt enter the part-top Z as `MP.ZC`. Check the tool can seal on that surface. Home separately and start at the taught clearance height. Verify the installed Delta X 2 interprets G90/G01 and that the software waits for the required move completion. Then set `MP.GeometryVerified = 1` and mode `1` for a single raised approach with the belt running. No vacuum is commanded in mode `1`.
4. **Try one physical pick.** Teach and verify the drop pose and the fitted contact height first with the belt stopped. Confirm the real vacuum commands and response, then enter the measured dwell and the worst contact-to-clearance time. The script rejects mode `2` if `belt speed × contact-to-clearance time` exceeds the validated tool/part slip allowance. Set `MP.TimedGripVerified = 1` only after this check and a stationary pickup succeed. Mode `2` refreshes the same UID before moving down. `TIMED_CYCLE_UNVERIFIED` means the commands finished; confirm the actual pickup and placement by observation. This version does not infer success from a delay or auto-retry. Stop the separate conveyor with its own controls when commissioning ends or if the robot run faults.

This mode requires a steady belt and a part/cup combination that tolerates the measured slip. If it cannot pass the slip and timing checks, use a motion implementation that follows the workpiece through contact. The script intentionally avoids relying on the current host `SYNC` endpoint adjustment for that phase.

## Event-driven design draft

This is a **G-Script design draft**, not a runnable recipe. It specifies one Delta X 2, one fixed camera, one part type and a conveyor with Run/Stop control only. It assumes no physical encoder. The conveyor is started separately for the first recipe and runs continuously through approach, pickup and placement. There is no belt speed command in either worker.

- [01-vision.gscript-draft](01-vision.gscript-draft) schedules inspection frames and updates motion estimates while the robot is busy.
- [02-robot.gscript-draft](02-robot.gscript-draft) selects one part, approaches above the belt, recomputes the intercept, picks while following it, and places it at one taught position.

`ON`, the event records and all recipe-specific primitives are proposed. `Passert` and `FUNCTION` already exist. The draft uses a separate extension so it is not offered as a runnable `.gcode` example. No runtime, firmware, or UI changes are part of this draft.

## Calibration and interception

Use robot-base coordinates (millimetres) throughout this recipe. Fix the camera and lighting. With the belt stopped, calibrate a 4-point homography from pixels to robot XY at the visible top surface of the sample part. Check independent points across the region. For a tilted but flat belt, also fit the physical pick surface `Zpick = a*X + b*Y + c` from at least three noncollinear measurements, and verify it at other points. A belt rotated in XY needs no Z slope unless its height actually varies. Use a same-height, vacuum-compatible part with a fixed tool orientation for the first recipe; vision angle can be logged before it is used for motion.

The camera should cover the final pick area and enough upstream travel to observe each part in several frames. Estimate XY velocity in mm/s from several capture-time observations of the same UID after mapping to robot XY. Reject uncertain associations, slipped parts, and estimates that are stale or outside the measured velocity range. An empty inspection frame is a valid result, not a detector failure.

Predict from the **capture timestamp**, not the detector callback time:

```text
time_to_contact = estimated time from now to actual tool contact
dt = current frame age + time_to_contact
XY_at_contact = XY_at_capture + XY_velocity * dt
Z_at_contact = pick_plane(XY_at_contact)
Z_velocity_on_plane = a*X_velocity + b*Y_velocity
```

Use one monotonic clock and consistent seconds in the calculation. Carry the original capture time through detection by `FrameId` and `RequestId`. Estimate arrival time using the actual start pose and measured queue, communication and motion delays. Recompute just before descent. The final plan carries its source frame, claim and latest allowed start time; reject it if any of those are invalid at dispatch. Reject a pick if the planned path, position uncertainty or time spent following the part through grip and lift does not fit the verified workspace and remaining pick window. Missing observations are allowed only inside a measured prediction horizon. The model does not use a virtual encoder as a measurement.

Current `G01 ... SYNC` applies a Cartesian endpoint correction in the host. The Delta X 2 branch sends a rewritten XYZ command (keeping `W` and `F`) whose timing replays the firmware planner (see `docs/delta-x2-motion-timing.md`); that alone does not demonstrate following throughout descent and vacuum engagement. `PexecuteMovingPickup` deliberately leaves the machine-specific execution open until the actual Delta X 2 firmware, timing and motion support have been verified. It is not a request to substitute a stationary descent and a vacuum delay.

## Recipe contract

The run starts in `PLAN_ONLY`: camera and tracking run, and each accepted or rejected plan is logged without claiming parts or commanding motion, vacuum, or belt outputs. Only a validated `LIVE` profile may use physical outputs. The profile must supply:

| Parameter | What to measure or teach |
| --- | --- |
| Camera and part | Camera source, locked camera settings, inspection period, part type, calibration and top-surface plane |
| Timing and tracking | Frame age limit, observation count, velocity range, prediction horizon, measured arrival and grip timing, uncertainty limit |
| Pick and place | Verified pick and clearance regions, approach speed and limits, fixed tool orientation, taught drop pose and safe path |
| Device state | Homed robot, supported moving-pick operation, verified vacuum output and grip feedback; explicit handling of stop and recovery |

- **Event delivery:** Vision and robot workers are independent. A worker runs one callback at a time. Timer ticks and tracking updates may coalesce while a worker is busy. Each accepted inspection must get its correlated result or an explicit timeout/failure. A robot callback uses the newest committed scene and reserves at most one UID. Only new, healthy vision data can authorize motion. Expired camera health or a control fault during a pick must be handled by the cell runtime even while a callback is waiting.
- **Ownership:** Before contact, an invalid plan abandons the claim without immediately retrying that UID on the same frame. After contact may have occurred, a timeout or ambiguous grip faults the cycle and leaves the target in recovery; no automatic retry, release to another worker, or vacuum-off operation follows from that uncertainty. A secured part is excluded from tracking selection; placement is recorded separately after release. Pending events from a stopped run cannot start another pick.
- **Moving pickup:** The execution backend must own the timed approach-to-contact, vacuum engagement and initial lift as a single bounded phase; the recipe waits for both confirmed grip and clearance before departing. A profile without validated grip feedback stays in `PLAN_ONLY` for this first draft.

## First validation passes

1. With the belt stopped, validate XY and pick height at independent reference points; keep motion disabled.
2. Run the belt with one sample part and inspect capture age, UID stability, velocity, predicted contact XYZ, timing and reject reasons in `PLAN_ONLY`. Compare predicted positions against subsequent frames before allowing motion.
3. After implementing the runtime, verify a supervised raised dry run: the predicted point must stay beneath the tool across the pick region. Exercise stale images, missing parts and Stop during approach.
4. Verify one supervised moving pickup with the measured belt speed and taught place pose. Revisit timing only after static geometry is correct.

See the [camera-to-robot calibration guide](../../docs/point-tool-calibration.md) for the existing calibration tools. The [encoder-based sorting example](../multi-robot-sorting/README.md) uses a different tracking source.
