# Geometry workspace

**Geometry** works with points, vectors, and coordinate transforms. Solving,
testing and saving a transform does not replace the mapping in Vision.

## Points and vectors

- **Points** saves project point lists as `Geometry.Points.<name>`. Enter
  XYZ or use the desktop's current robot-position readout, then choose
  **Append point** or select a row and use **Update selected**. The list exposes
  zero-based fields such as `#Geometry.Points.PickPositions.0.X` and `Count`.
  This does not add objects to a Tracking List.
- **Vectors** calculates a scaled direction from two XYZ points. **Save as
  variable** exports the result under `Geometry.Vectors.<name>`. It does not
  change conveyor motion or tracking settings.

## Camera-to-robot mapping

1. Mount the camera securely and select its production resolution in **Devices**.
   Configure lens correction, Perspective and Crop before mapping. Keep
   automatic motion stopped while collecting points.
2. In **Vision**, select the camera and job, then
   choose **Calibrate XY…**. Manual control remains available beside the image.
   Use **4-Point Planar** for a tilted camera on a flat working plane.
   **2-Point Similarity** is for negligible residual perspective and includes
   **Flip image Y** to select the correct handedness.
3. **Capture image** freezes a processed frame without updating tracking.
   Place each numbered image marker and enter the corresponding measured
   robot X/Y in millimeters. Keep the marks spread out, on the height of the
   feature being detected, and in the same robot work frame. The draft solves
   automatically when the pairs are complete; **Matrix** exposes its values.
4. To measure the error before applying, select **Check point** (optional).
   Click another mark not used to solve the transform. Jog to the same mark,
   stop, and click **Record XY → Check**, or enter its measured X/Y. Compare the
   displayed Euclidean XY error with the tolerance required by your cell.
   Use several independent locations to validate the full working area; a
   single passing point does not prove the whole plane is accurate.
5. Choose **Apply mapping** when the references are valid. If **Check point** is enabled, complete the check within tolerance or switch it off. This updates
   mapping for the selected job and camera, including the Cell 3D
   coverage. No transform name or named variable is needed. **Cancel** leaves the
   active mapping unchanged. A source or processing change requires a fresh
   frame before applying a draft.
6. With the live picture in **Vision**, use **Read XY** to confirm the
   active mapping with several known marks. The mapped plane provides XY only;
   teach the actual pick Z separately.

## Map between two XY frames (no camera)

In **Geometry → Transforms**, enter the source frame, target frame, and their
units. Enter the coordinates as measured in those units; unit labels do not
perform an extra conversion. Choose **2-point similarity** for translation,
rotation and uniform scale (optionally reverse source Y), or **4-point planar**
for a projective mapping between planes. Spread the references over the work
area; do not use collinear points for a planar mapping.

For example, name a similarity transform `TrayToRobot` with both frames in mm:

| Pair | Tray X | Tray Y | Robot X | Robot Y |
| --- | ---: | ---: | ---: | ---: |
| Reference 1 | 0 | 0 | 100 | 200 |
| Reference 2 | 10 | 0 | 100 | 210 |
| Independent check | 4 | 3 | 97 | 204 |

Choose **Save as variable** once the reference pairs define a valid transform.
For an optional accuracy check, enter an independently measured source and target
in **Check point**. When using a check point, the XY error must be within
**Max. check error** (in target units) to save. Clear all four check fields to
skip the check. The matrix and frame details are stored in the current project. A
single passing check does not establish accuracy across the entire work area.

GScript can apply the saved matrix without moving a device:

```gcode
#RobotXY = #Geometry.Transforms.TrayToRobot.Map(5,6)
; #RobotXY.X = 94 and #RobotXY.Y = 205 (mm). No Z is inferred.
```

**Apply & Verify** can test more source points using the saved variable.
**Geometry → Interpolation** retains the separate multi-point grid tools.
Neither operation changes the camera calibration in Vision.

## Measure the conveyor direction and encoder scale

Open **Vision → Output**. Choose the tracking list under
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
5. Click **Save & apply**, then **Start tracking**. **Run → Tracked**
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

## Tracking settings

Open **Vision → Output → Tracking runtime…** to configure the
tracked-object list, encoder, direction, and real-time queue limits.

## Recalibrate when

- camera mounting, focus, resolution, crop, or distortion correction changes;
- the conveyor plane, robot base, tool center point, or product height changes;
- validation error grows beyond the cell acceptance limit;
- a saved mapping cannot be identified or its coordinate frames are unknown.

Keep calibration files, validation measurements, camera settings, and the active
mapping variable under the same versioned machine configuration.
