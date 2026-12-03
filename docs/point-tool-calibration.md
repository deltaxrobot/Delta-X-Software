# Geometry workspace

**Geometry** works with points, vectors, and coordinate transforms. Solving,
testing and saving a transform does not replace the mapping in Object Detector.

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
2. In **Object Detector**, select the camera and detector profile, then
   choose **Calibrate XY…**. The dialog stays in Object Detector.
   Use **4-Point Planar** for a tilted camera on a flat working plane.
   **2-Point Similarity** is for negligible residual perspective and includes
   **Flip image Y** to select the correct handedness.
3. **Capture image** freezes a processed frame without updating tracking.
   Place each numbered image marker and enter the corresponding measured
   robot X/Y in millimeters. Keep the marks spread out, on the height of the
   feature being detected, and in the same robot work frame. The draft solves
   automatically when the pairs are complete; **Matrix** exposes its values.
4. Choose **Verify point** and click another physical reference not used to
   solve the transform. Enter its independently measured X/Y. Compare the
   displayed Euclidean XY error with the tolerance required by your cell.
   Use several independent locations to validate the full working area; a
   single passing point does not prove the whole plane is accurate.
5. Choose **Apply mapping** after the independent check passes. This updates
   mapping for the selected detector profile and camera, including the Cell 3D
   coverage. No transform name or named variable is needed. **Cancel** leaves the
   active mapping unchanged. A source or processing change requires a fresh
   frame before applying a draft.
6. With the live picture in **Object Detector**, use **Read XY** to confirm the
   active mapping with several known marks. The mapped plane provides XY only;
   teach the actual pick Z separately.

## Offline geometry tools

- In **Geometry → Transforms**, use **Save as variable** to export a reusable
  QTransform under `Geometry.Transforms.<name>` without affecting Object
  Detector. **Use in Detector** remains a separate, optional action there.
- **2-Point Numeric** solves from manually entered pairs and saves only to a
  variable. It does not require a camera.
- **Multi-Point (Advanced)** keeps the existing grid interpolation tools. A
  saved interpolation is separate from the Detector's active planar mapping.
- **Apply & Verify** accepts a saved transform variable and a test image
  point in pixels. Enter measured XY to compare the mapped and actual point
  without changing the saved transform or any device settings.

## Measure the conveyor direction and encoder scale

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

## Tracking settings

Open **Object Detector → Track → Tracking runtime…** to configure the
tracked-object list, encoder, direction, and real-time queue limits.

## Recalibrate when

- camera mounting, focus, resolution, crop, or distortion correction changes;
- the conveyor plane, robot base, tool center point, or product height changes;
- validation error grows beyond the cell acceptance limit;
- a saved mapping cannot be identified or its coordinate frames are unknown.

Keep calibration files, validation measurements, camera settings, and the active
mapping variable under the same versioned machine configuration.
