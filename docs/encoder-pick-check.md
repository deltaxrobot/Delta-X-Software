# Encoder Pick Check

Use this diagnostic to measure how well the encoder predicts a pick position on a
continuously running conveyor. It records CSV only: it does not run a G-Script,
claim or consume a tracked part, or send robot, vacuum or conveyor commands. It
uses the normal encoder reads already made by Detector tracking.

## Set up and record

1. With the belt stopped, set up a physical encoder in **Devices** and verify
   distance and direction: moving the belt a known distance must produce the
   corresponding signed millimetres in Tracking. Configure the belt vector in
   the same XY coordinates as the detector's calibration. A **Virtual Encoder**
   is supported for rehearsal only; its CSV rows have `source=virtual`.
2. In **Object Detector**, select the camera and calibrate XY on the surface
   where the camera sees the top of the part. Check several independent points.
   Under **Send to**, choose the Tracking List that uses this encoder and start
   **Tracking**, not **Preview**. Set a frame rate that the camera and detector
   can sustain. Pause other scripts and avoid concurrent encoder reset, changes
   to the route or calibration, and independent encoder polling during the check.
3. Leave the robot idle. Start the belt separately using its normal controls.
   In the Tracking List, open **Encoder Pick Check…**, set a **Contact lead**
   (200 ms is a starting point for comparison, not measured robot timing), and
   choose **Record CSV…**. Feed one part at a time. Keep tracking on after the
   part leaves the image so the normal encoder reads can complete the comparison.
4. Press **Stop recording** and open the CSV at the displayed path. Repeat with
   the lead you expect from planning to physical contact. The check predicts XY
   only and does not solve robot arrival, approach, workspace limits, or Z.

## Read the results

- `predicted_x_mm/y_mm`: predicted XY at the hypothetical contact time. The
  model estimates signed belt speed over up to 250 ms of recent encoder data
  (at least three samples spanning 60 ms).
- `encoder_x_mm/y_mm`: XY recalculated from the **same mapped observation**,
  using later encoder samples that bracket the hypothetical contact time.
  Encoder travel at image capture and contact is linearly interpolated; no
  comparison is made if either bracket is too wide. **Max. encoder gap** starts
  at 150 ms. Use a faster reliable capture cycle rather than widening this
  without first examining the observed gaps.
- `along_error_mm` is measured minus predicted travel along the configured
  direction; `xy_error_mm` is the magnitude of the XY difference.
  `COMPARED_WITH_ENCODER` means a comparison was possible, not a pass.
- `capture_ms`, `plan_ms`, and `target_ms` use the same monotonic time base,
  relative to the start of this recording. Blank values were unavailable.
  `WARMUP`, `MULTIPLE_PARTS`, `NO_CAPTURE_BRACKET`,
  `NO_CONTACT_BRACKET`, and `CONTACT_SAMPLE_TIMEOUT` indicate missing
  evidence, not zero error. Stopping before pending comparisons finish records
  those rows as `STOPPED`.

This is a check of **extrapolation against the encoder**, not an independent
measurement of the object's true XY. The encoder is timestamped on software
receipt, and the camera uses the host capture timestamp (or a native backend
timestamp mapped to that clock). They are not hardware-latched together.
Calibration bias, belt/part slip and camera or serial latency can therefore
remain even if the CSV residual is small. Check true XY against a separate
physical mark or a second observation before using any result for motion.
