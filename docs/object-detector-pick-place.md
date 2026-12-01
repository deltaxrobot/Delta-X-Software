# Object Detector pick & place

In **Program → Create → New from template**, select **Object Detector — tray pick & place** for stationary parts or **Object Detector — conveyor pick & place** for encoder-tracked parts.

Choose camera, detector, robot and allowed XY pickup bounds. For conveyors, select the encoder's **Tracking ID** and positive travel direction in robot XY: `(0,1)` is +Y, `(1,0)` is +X. Direction is normalized; calibrated/reversed encoder output must be in mm.

## Camera and program setup

1. Configure the source in **Devices → Cameras**. Tune detection and enable **Track objects** in Object Detector.
2. In **Devices → Cameras → Setup → Coordinates**, calibrate pixel → robot XY mm and set Coordinate target to `robot0`, `robot1`, etc. Changing the label alone is insufficient. These basic templates do not convert a conveyor frame to another robot frame; use shared-conveyor Automation Setup for that.
3. Generate the program. Default `DryRun=1` reads parts, logs XY and releases claims without robot/tool commands. Conveyor DryRun still reads the encoder.
4. Set `SafeZ`, `PickZ`, `PlaceX/Y/Z`, `TravelFeed`, `PickFeed`, pickup bounds and tool confirmation. SYNC requires robot speed above belt speed. Templates use `M03` suction / `M05` release; adapt to the actual protocol. Configure **Require vacuum confirmation** and a feedback variable if available.
5. After checking configuration, set `Configured=1`, `DryRun=0`. Templates do not home automatically. Each robot/thread uses its own `R0`, `R1`, etc. variable prefix; additional workers must not share result prefixes.

Generated sequence:

`Wait for frame → claim in bounds → Safe Z → refresh → approach → refresh → contact → grip/confirm → complete pickup → retract → place → release → retract → repeat`.

Complete records **pickup before transfer**, preventing a failed placement from offering an already removed part to another robot. Count successful placements separately after release/retraction. These basic templates do not retry grip faults automatically.

## Commands

```gcode
; Stationary parts: trackingId=-1
M98 PvisionConveyor("camera-id", -1, 0, 1)
; Moving belt: tracking0, positive travel along robot +Y
M98 PvisionConveyor("camera-id", 0, 0, 1)

M98 PvisionPick("camera-id", #R0Pick, robot0, -180, 180, -180, 180, Blob, -1, 30000)
IF #R0Pick.Found == 1 THEN
 M98 PvisionRefresh("camera-id", #R0Pick.Token, #R0Pick)
 ; Perform pickup, or return the unprocessed part:
 M98 PvisionRelease("camera-id", #R0Pick.Token)
ENDIF
```

- `visionPick(camera, result, robot, minX, maxX, minY, maxY[, algorithm[, classId[, leaseMs]]])` selects a confirmed track with valid mm coordinates, currently in bounds. Defaults: Blob, any class, 5000 ms lease. Mapping must match the robot.
- `visionRefresh(camera, token, result)` updates the **same claimed part**. Expiry, out-of-bounds position, source loss or encoder loss faults rather than substituting another part. Input/output can share prefix `#R0Pick`.
- `visionConveyor(camera, trackingId, directionX, directionY[, latencyMs])` binds this run. `-1` disables compensation. Latency defaults to 0, range 0–1000 ms; subtract measured latency from the image timestamp before anchoring encoder data. Mode cannot change with active claims. Physical encoders require a valid profile.
- `visionComplete`/`visionRelease` retain token ownership rules. Stop/fault/encoder reset invalidates tokens; uncertain claimed parts are not automatically returned to the queue.

Results include `Compensated`, `VelocityX/Y`, `EncoderAgeMs`, `EncoderAtCapture`. Conveyor templates pass velocity into `SYNC robotN (...)` and use `G01 ... SYNC` for approach/contact. This uses the existing software motion mechanism, without a new firmware command. Interception calculations have bounded iterations and a 30-second intercept horizon; nonconvergence faults before motion.

## Conveyor limits

The bridge samples encoders about every 50 ms without overlapping pending reads. It interpolates encoder position at image capture time, extrapolating at most 75 ms past the latest sample. Current data must be within 150 ms, with sample gaps at most 250 ms. Current position uses encoder displacement; velocity comes from the two latest samples. Missing data prevents valid claims.

Image/encoder timestamps are software timestamps. USB/RTSP may buffer before reception; measure latency and physical pickup error. Abrupt acceleration or slip can invalidate the velocity model.

In basic mode, the camera must still observe the part when first claiming it, and the part must be in pickup bounds. After claim, encoder tracking can continue outside the image during the lease while camera/encoder remain live/fresh. For upstream pickup after parts leave the image, use [shared conveyor calibration](automation-calibration.md#one-camera-multiple-robots-one-conveyor). Cross-camera UID fusion is unavailable. Prefer one detector per pickup pipeline to avoid separate algorithm IDs for the same part.

## Verification

Tray/conveyor templates run through the real runtime with mock robot responses and synthetic camera/encoder data. Tests check pickup/place order, token refresh, DryRun command suppression, part/encoder loss before grip, bounds, ownership and encoder reset. Physical pickup has not been accepted on actual hardware.

Examples are in `script-example/object-detector-pick-place/`. Replace `camera-a` with the actual ID, or generate from Program to populate the selected camera.


## Upstream pick commands

`PvisionProfile(camera, robot, #Job)` reads the project’s saved upstream setup, including its conveyor frame, timing, tool, fixed W and destination. The bundled 3D program uses this entry point. Automation Setup embeds the calibrated frame and route in generated programs.

`PvisionPick` reserves one eligible UID and predicts when both approach and contact can finish inside the pickup window. `PvisionMove(camera, token, approach)` and `PvisionMove(camera, token, contact)` replan from the current robot state and latest usable observation. Each sends one absolute move through the normal device broker. An expired token, stale sample, unreachable contact or expired dispatch deadline stops the move. Confirm the grip before calling `PvisionComplete`.

For the device settings, calibration measurements and a complete simulated cycle, see [One upstream camera and a belt without an encoder](automation-calibration.md#one-upstream-camera-and-a-belt-without-an-encoder).
