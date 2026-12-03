# Detector Tools: set up, calibrate, and use from G-Script

Multi-Tool jobs analyze the same image with several tools. They are not
pick-and-place recipes: destinations, robot motion, and vacuum are configured
in the program. The legacy single-tool algorithms and conveyor scripts are
unchanged.

## The Vision workspace

**Vision** works on one **Job** at a time, chosen at the left of the toolbar. A
job keeps its parts, calibration and output together, and programs name it in
`detect()` (for example `detect0`). Setup follows five steps shown above the
image. Each step shows its state: a check mark when it is ready, an exclamation
mark when it needs you.

| Step | What you do there | Tools above the image |
| --- | --- | --- |
| 1 Image | Choose the camera and the area to process | **Crop**, **Perspective…** |
| 2 Parts | Choose how parts are found and teach their look | **Filter** or **Tools…** |
| 3 Calibration | Link image points to robot X and Y | **Calibrate XY…**, **Read XY** |
| 4 Output | Choose where parts go: the program only, or a tracking list for a moving belt | **Read XY** |
| 5 Run | Start tracking and watch the detected and tracked parts | **Read XY** |

If **Start tracking** cannot start yet, clicking it opens the step that is
missing and shows the reason. The same reason appears on the **Run** step with
a button that takes you to the step to fix.

## 1. Connect and prepare the image

1. In **Devices**, connect the USB or industrial camera. In **Vision**,
   select it as the source and note the **Job** (e.g. `detect0`).
2. Start **Preview**. Secure the camera and focus it. Use even lighting; lock
   exposure and white balance where possible. A matte, contrasting background
   helps especially with white parts. Do not let parts touch or overlap.
3. If using lens calibration, **Perspective** or **Crop**, set these first.
   Perspective corrects how the image looks; it does not establish robot
   coordinates. Keep the detection region away from the robot and destinations.
   Stop continuous tracking for a stationary workpiece.

## 2. Teach several types

1. In **Vision → Parts → Algorithm**, select **Multi-Tool**. Click
   **Tools…**. The editor captures one processed image; use **Capture image**
   to take another.
2. Click **Add tool**. Set a name (e.g. `Green`), leave **Color Blob** selected,
   click **Sample color and size**, then draw a box around one whole part with
   a little visible background. Set **Size tolerance (%)** as needed.
3. Repeat for Red, Yellow, and White in the same job. Note the numeric type
   IDs shown to the left of each name. Names can change without changing IDs.
   **Intensity Blob** provides a light/dark threshold; **Circle** uses a pixel
   radius range and edge/center thresholds. These are separate tools, not steps
   that alter the next tool's image.
4. Click **Test tools**. Each color should have one outline and the correct
   label. An overlapping match from two tools is marked **Ambiguous** and is
   excluded from published lists. Fix the sample, light, or size before using
   motion. Click **Save** and check several new arrangements under **Preview**.

## 3. Calibrate real XY

Use **Vision → Calibration → Calibrate XY… → 4-Point Planar** when the camera is tilted.
Select the same camera and job before calibrating.

1. Put four widely spaced reference marks around the working region, **on the
   plane of the feature you detect**. For a raised part viewed at a slant,
   calibrating to the bare table instead of the part's top can shift the result.
2. With the robot stationary, click **Capture image**. Click each numbered mark
   on the image and enter its measured **robot work X/Y in mm**. Use consistent
   work offsets throughout setup and operation.
3. Use **Verify point** on a reference not used to solve the mapping. Enter its
   measured XY, then click **Apply mapping** when verification passes. Use
   **Vision → Calibration → Read XY** to check several
   more positions. A two-point similarity can be used for an already rectified
   plane, but cannot correct arbitrary perspective by itself.
4. Recheck calibration if the camera moves, the working plane height changes,
   or the processed image geometry changes. Calibrated XY is not a source of
   pick Z; teach that height on the robot.

## 4. Run the workshop program

Open `04-table-color-sort.gcode` or use **Program → New from template… →
Tabletop color sorting**. Save your own copy. If your job is not `detect0`,
change the job argument in the program.

- **Mode 0 (default):** Run. The program stops preview, takes one frame, and
  sends **no robot commands**. Inspect `VisionLists.Parts` in **Variables**:
  compare each type and XY with the physical parts. For a saved image, use the
  test-media source and calibrate it as a separate input if testing real XY.
- **Before mode 1:** Home the robot manually in a clear cell. Teach park
  outside the camera view, clearance Z, pick/drop Z, verified XY limits and
  feeds, and four non-conflicting destinations. Match the IDs to the tools.
  Verify that all paths and the initial move to clearance are unobstructed,
  then set `Sort.Taught` to 1. Start with low validated feeds.
- **Mode 1:** Supervised single cycle at clearance Z, without descent to parts
  or vacuum commands. Confirm the robot passes above the correct XY targets
  and that it is outside the image at park.
- **Mode 2:** Enter the verified hardware-specific vacuum ON/OFF commands and
  test one cycle with `Sort.Cycles = 1`. Clear destinations or use separate
  bins: the sample uses a fixed destination per color, not a tray grid.
  The sample uses timed vacuum delays; it does not confirm pickup. Validate
  gripping or add vacuum feedback before unattended operation. Only set
  `Sort.Cycles = 0` after qualification if you want continuous repetition.

## G-Script and shared variables

```gcode
detect("detect0", "Parts")
readDetection("Parts", 0, "First")
IF #VisionItems.First.Found == 1
    logMessage(#VisionItems.First.X)
    #VisionLists.Parts.0.Ignored = 1
ENDIF
```

- `detect(profile, list[, allowTestMedia])` waits for one correlated frame. V1
  requires the named job to be selected in the workspace; it does not
  switch inputs. By default it requires a live camera. Pause preview when
  necessary for cameras that process only one capture at a time.
- `VisionLists.<list>` contains `Status`, `Count`, `FrameId`, `Frame`,
  `CaptureNs`, `Revision`, `TestMedia`, and `Ambiguous`. Each zero-based
  row includes `Type`, `Label`, `X/Y/W/L` in mm, `U/V` in processed
  pixels, `AngleKnown`, `A` (degrees when known), and `Ignored`.
  Blob angle is an axis, not a front/back orientation. Circle detections
  do not publish an angle. No inferred depth is exported.
- A valid empty frame has `Status = "OK"` and `Count = 0`. A failed capture
  or absent mapping clears previous rows and faults the script. An external
  detector must send image-space detections for this command; its legacy
  conveyor/world path is unchanged.
- `readDetection(list, index, result)` copies a row into
  `VisionItems.<result>`, returning `Found = 0` and no old pose if absent.
  Programs and plugins can edit row variables (not the list metadata).
  These are runtime variables. Preview does not overwrite them; the next
  explicit `detect` using the same list name replaces the entire list. Give
  concurrent workers distinct list **and** item names.
