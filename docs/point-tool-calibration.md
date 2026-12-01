# Camera-to-Robot Calibration Guide

The **Calibration** workspace converts camera-image coordinates into robot-workspace
coordinates and provides the supporting direction-vector, verification, and
tracking-runtime utilities used by a conveyor cell. Complete calibration with the production camera resolution,
lens settings, mounting position, and conveyor height. Changing any of these
invalidates the result.

## Before you start

1. Mount the camera and robot rigidly and level the working conveyor plane.
2. Select the production camera resolution and disable any automatic crop or
   resize that will not be used during production.
3. Home the robot, verify its tool center point, and use millimeters for robot
   positions.
4. Place reference marks across the robot picking area. Measure each robot
   position with the same tool center point and Z plane.
5. Stop automatic motion while collecting or editing reference pairs.

## Recommended workflow

Open **Calibration** and follow the four steps shown in
**Camera-to-Robot Calibration**.

### 1. Choose a mapping method

- **2-Point Similarity Transform** is the recommended starting point
  for a flat conveyor with small perspective and lens distortion. It corrects
  translation, rotation, and uniform scale.
- **4-Point Planar Homography** compensates for a camera viewing one
  flat conveyor plane at an angle. Use four non-collinear references distributed
  around the picking area.
- **Interpolated Mapping (3+ reference pairs)** is intended for residual or
  non-uniform error across a larger workspace. Three pairs can build a grid,
  four pairs are required for leave-one-out validation, and six or more
  distributed pairs are recommended for production.
- **Scaled Direction Vector (2 robot positions)** calculates a direction vector
  with a requested output magnitude. It does not replace coordinate calibration.

Select the transform model and press **Open Model**.

For **2-Point Similarity Transform**, use **Pick points on image…** or open
**Object Detector → Calibrate XY…**. The tool freezes one processed image
(including the detector's resize, Perspective and Crop Area). Click two
well-separated marks on the working plane. Enter **X** and **Y** in millimeters
beside each mark. Press Enter in X to move to Y, or drag a marker to refine its
pixel position. **Verify point** reads the draft robot coordinates at a third
mark that was not used to solve the transform. Two points cannot resolve
handedness; toggle **Flip image Y** if the third point lands on the mirrored
side. Compare against the measured robot position before clicking **Apply**.
Apply saves the mapping for the selected detector and source. With a frame
displayed in **Object Detector**, turn on **Read XY** next to **Calibrate XY**.
Hover over the image to read robot X and Y in the top-right corner. Click to
pin the coordinates and copy them as `X, Y, 0`. Right-click to unpin.

For **4-Point Planar Homography**, use the image in that section. **Capture
image** takes and freezes a preview frame from the current detector input; it
does not read the encoder. Click points 1 through 4 on the image, then enter
the measured robot XY for each numbered row. Select a row to replace its point
or drag the marker to refine it. Ctrl+scroll zooms; **Fit** resets the view.
**Solve and apply** saves the transform for the selected detector and camera.
Use **Verify point** and click an independent reference on the same image to
read its robot XY. Changing the source or processing geometry discards the
draft, because those image coordinates no longer belong to the current input.

### 2. Collect paired points

For each reference, record both coordinate spaces:

- **Image (px):** the reference center in the processed image used by the detector.
- **Robot (mm):** the measured tool-center position at the same reference.

Use references that are far apart and avoid nearly identical or collinear points.
For perspective and multi-point calibration, cover both ends and both sides of
the production picking area.

### 3. Calculate and store the mapping

For a reusable transform in the manual tools, enter a descriptive variable name,
calculate the mapping, and save it. Keep the
mapping name stable because tracking and G-Script programs refer to it. A
successful calculation is not sufficient evidence that calibration is accurate;
validation is mandatory.

### 4. Validate before production

Open **Apply Transform to Test Point**. Test independent reference points that
were not used to solve the transform. For each test point:

1. Enter its image coordinate and select the stored mapping variable.
2. Calculate the output robot coordinate.
3. Compare the output with the measured robot position.
4. Record X/Y error and total planar error.

Define an acceptance limit for the cell before commissioning. The limit must
include object-detection uncertainty, camera calibration error, robot repeatability,
tool-center error, conveyor tracking latency, and the mechanical pick tolerance.
Do not activate automatic picking when validation exceeds that limit.

### 5. Measure the conveyor direction and encoder scale

Open **Object Detector → Settings → Track**. Choose the tracking list under
**Send to**, select its **Encoder**, and open **Calibrate belt**.

1. Put a mark on the belt or secure a reference part so it cannot slide or
   rotate. Stop the belt at A. Enter the mark’s XYZ coordinates in millimetres
   in the Robot 1 tracking frame. On a level belt, **Camera** captures a fresh
   image so you can click the mark and fill X and Y using the active camera
   mapping. Use a planar homography for a camera mounted at an angle. Enter XYZ
   directly if the belt’s travel has a Z component.
2. Move downstream, stop at B, and measure the same mark again. Measure over
   at least 100 mm where practical. A → B defines positive belt travel.
3. Enable **Calibrate encoder scale** if the device reports raw units or its
   scale is unknown. Click **Read** at each stop, or enter the recorded raw
   values. The software divides the measured distance by the absolute change
   in the encoder reading and infers the polarity. To keep the current scale,
   leave this option clear and select **Raw reading decreases downstream** if
   needed. Without a scale profile, readings are treated as millimetres.
4. For an independent check, stop at a third position and enter its coordinates
   and encoder reading in **Check**. Compare the reported error with the
   cell’s tolerance. Take another reading if the belt slips against the encoder
   roller or the reference moves on the belt.
5. Click **Save & apply**, then **Start tracking**. **Objects → Tracked**
   and G-Script use the same positions. The conveyor map shows the belt
   direction and the current tracking bounds.

Tracking adds `unit(B − A) × signed encoder travel in mm` to the robot
coordinates. It uses each detection’s encoder reference to account for belt
motion during image processing, then applies subsequent encoder changes to
the existing object ID. Reversing the belt reverses the position update.
The encoder scale is shared by all lists using that encoder. The measured
direction is saved per tracking list. Applying a different direction, changing
the encoder calibration, or resetting the encoder reacquires the affected
objects. Changing the selected encoder or its routed channel requires checking
the measured belt calibration again.

## Supporting tools

### Position List Editor

This section appends robot positions to an object-list variable. It is useful for
place locations and recipes, but it does not calibrate the camera.

### Tracking Runtime Configuration

Configure object-list and encoder sources only after mapping validation. Start
with conservative queue and stale-data limits. Confirm that tracking rejects old
camera frames and encoder samples rather than extrapolating indefinitely.

## Recalibrate when

- camera mounting, focus, resolution, crop, or distortion correction changes;
- the conveyor plane, robot base, tool center point, or product height changes;
- validation error grows beyond the cell acceptance limit;
- a saved mapping cannot be identified or its coordinate frames are unknown.

Keep calibration files, validation measurements, camera settings, and the active
mapping variable under the same versioned machine configuration.
