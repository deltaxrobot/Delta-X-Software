# Object Detector

Open **Operate → Cameras** to manage cameras in **Devices**. Use **View** on a
camera to open its feed in **Object Detector**. Select a feed or use the camera
selector to switch the right panel between cameras. **Focus camera** enlarges
the selected feed. **Show grid** displays all feeds again.

## Practice with three parts

Use the [practice image](assets/object-detector-parts.png) to try detection and
inspection without a camera or robot. In the app, the link saves the PNG to disk.

![Three bright parts on a dark background](assets/object-detector-parts.png)

1. In **Devices → Cameras**, choose **Other source… → Image / video**. Name it
   `Practice`, browse to the PNG, and click **Add & start**. The tile shows
   **Live · Preview only** before a detector is enabled. Click **View** on its
   device card if Object Detector is not already open.
2. Select **Practice**. In **Detect**, turn on **Blob**. Its settings appear
   below the detector switches. Choose **Manual** under **Separate by**,
   set **Threshold** to **128**, and leave **Invert** off. Use
   **Min area (px²)** **100** and **Max area (px²)** **100000**.
3. Switch the preview to **Blob mask**. The three parts should be white and
   separate, with the rest of the image black. Switch back to **Overlay** and
   open **Objects**. Expect three rows with pixel positions. With **Tracking →
   Motion → Track objects** enabled, the rows become **Tracked** after confirmation.
4. In **Inspect**, enable **Check object count**, select **Blob**, and set
   **At least** and **At most** to **3**. Leave **Require mm coordinates** off for
   this image. Expect **OK**. Set **At most** to **2** to get **NG**. Set **At least**
   back to **3** to restore the three-part check.
5. Click **Review** and tune the mask on a held frame. Resume before using
   results from a program. In **Inspect**, **Copy G-Script** produces a read
   loop using this camera's ID. Paste it into a G-Script program and run it to
   log the count. Stop the program when finished. This example contains no
   motion or output commands.

## Connect and configure a real camera

1. In **Devices → Cameras**, choose **Open webcam**, select webcams by name, and click
   **Start selected**. For a network stream or other source, use **Other source…**.
   Each device card has **Start / Stop**, **Setup** and **View**.
2. Choose **Setup → Image** on the device card. Apply the final capture size,
   rotation and region before calibrating. Choose **Devices** to return, then
   **View** to tune detection in Object Detector.
   If the live image is the only requirement, leave detection and calibration off.
3. For robot use, finish **Camera setup → Coordinates**, verify an independent
   mark, and check that **Objects** shows the expected coordinates in mm.
   Verify output with a read-only G-Script program before setting up a pickup job.

The device card's **…** menu includes **Start on startup** and **Replace camera…**.
A started named webcam reconnects to its existing tile when the system sees the
same device again. Press **Stop** while it is offline to cancel that reconnect.
If you choose a different webcam with **Replace camera**, the tile keeps its ID
and detector settings. Recheck lens and coordinate calibration for the new camera.

If no devices appear, reconnect USB and click **Refresh** in the webcam picker.
Allow camera access and close other apps using it. On macOS, check **System
Settings → Privacy & Security → Camera**. Bind older **Index N (legacy)**
configurations to a named device before opting in to startup.

## Sources

- **USB camera**: named webcam with a saved device ID; failures do not switch to a different device. Older index setups use the legacy OpenCV capture path. Use one acquisition source per physical camera.
- **Current camera**: reuse the existing feed configured through **Camera setup → Source → Shared source setup…**, including industrial/phone sources. Start acquisition there. Several experimental pipelines can share this feed.
- **Image / video**: still images or files. Video stops at EOF; Start restarts. Loop video resets tracks at each loop. Playback respects source FPS and Max FPS; slow processing can slow playback.
- **Stream URL**: RTSP/HTTP(S), requiring OpenCV with FFmpeg. Backend open/read limits are four/two seconds.
- **Orange Pi**: enter the server's base HTTP(S) address, including its port when needed. See [Orange Pi camera](orange-pi-camera.md).

Limits: 16 sessions, 1–30 FPS per camera. Throughput depends on CPU, models, resolution and bandwidth. Simultaneous physical USB/RTSP acceptance remains required.

## Detection

Multiple built-in algorithms can run on one camera. **External** replaces them with your own application on that camera, through authenticated DXS1. Choose Process app images or Send own detections, then use Run / Connection / Test / Guide in Detect → External. Results share mapping, tracking, inspection, counting and G-Script; see [External detectors](external-detector.md).

Built-in algorithms:

- **Blob**: Manual, Otsu, Adaptive Gaussian or HSV thresholds, Gaussian blur, Open/Close/Open + Close morphology, inversion and contour-area filters. OpenCV hue is 0–179; Min > Max wraps across 179 → 0 for red. Blob mask shows segmentation. These filters apply only to Blob, without altering YOLO/template inputs.
- **Circle**: Hough circles with min/max radius, center spacing, edge threshold and votes. Blob min/max area also filters circles. Results use bounding boxes.
- **Template**: import with `+`, or **▣** and drag on preview. Images are stored in AppData. Rename inline, enable individual templates, remove with `−`. Matching uses grayscale normalized SQDIFF, confidence = 1 − error. Rotation/scale invariance is unavailable.
- **YOLO**: YOLOv8/YOLO11 detection ONNX on CPU through OpenCV DNN. Match **Input size** to the export. Use batch 1, `nms=False`, raw output `[1, 4 + classes, anchors]`. Segmentation, pose, YOLOv5 and end-to-end NMS exports are unsupported. Start with **Classes** set to **All**, then enter specific zero-based IDs, such as `0, 2`. An invalid or out-of-range ID blocks automation output. In **Labels**, preserve class order and use an empty entry for an unnamed class. NMS is per class.

Example export: `yolo export model=best.pt format=onnx imgsz=640 batch=1 nms=False dynamic=False`. The app does not download models or install Python. References: [Ultralytics ONNX](https://docs.ultralytics.com/integrations/onnx/), [OpenCV YOLO DNN](https://docs.opencv.org/5.0/tutorials/dnn/dnn_yolo/dnn_yolo.html).

## Review and recipes

**Review / Resume (F6)** holds one selected-camera frame for detector tuning. Changes reprocess that frame in its worker; other cameras continue. Review does not accumulate tracker confirmations or provide valid Pass/Ready. **Next frame (Ctrl+Right)** advances a reviewed video. Resume restarts tracking history. USB/stream buffers may persist during Review; Resume does not guarantee exposure synchronization.

**Overlay / Image / Blob mask (F7)** switches preview mode. Snapshot saves the displayed processed image/mask without overlays. Template selection retains the image present when dragging starts; Esc cancels. Camera Setup's Freeze view only freezes display while detection continues.

**Recipe → Save / Load** transfers built-in detector, tracking, inspection and
counting settings with embedded template PNGs. The receiving camera keeps its
source, ID, FPS, startup preference, calibration and local External setup.
Disable External on the receiving camera to use built-in detectors. YOLO retains
a model path. Reselect the model on another machine. Limits are 32 MB per recipe,
100 templates, 16 megapixels per template and 32 megapixels of decoded images.

## Inspection and variables

**Inspect → Check object count** checks quantity for a detector and optional
label. **1–1** requires exactly one matching part. **0–0** requires an empty
set of matching detections. **Require mm coordinates** checks calibration against
the current processed image even for **0–0**. Verdicts are **Off**, **OK**, **NG**
and **Error**. Use one detector for the count to avoid counting the same part twice.

**Copy prefix** copies `visionOutput.c_<cameraId-escaped>`: `-` becomes `_h`, `_` becomes `_u`. Add `.Ready`, `.Count`, `.MatchedCount`, `.Pass` or `.Objects`; prefix reads with `#` in G-Script. Variables are project-scoped runtime data. Ready/Pass/counts become zero during Review, stop, waiting, configuration changes or faults.

Objects JSON includes cameraId, frameId, revision, ready, reason, review and
verdict. The app publishes the frame snapshot and its numeric variables together.
Use the JSON or a G-Script Read/Wait when several fields must belong to the same
frame. Live snapshots update up to about five times per second. Review results
remain available for tuning with `ready = 0`.

## Objects and tracking

Objects lists ID, label, confidence and New / Tracked / Lost state. Filter by label, algorithm or ID; selecting a row highlights the image. **Pick px** shows the pickup point in the processed image. **Pick mm** shows that point after valid coordinate mapping. Tooltips show algorithm/dimensions. **Export table…** exports filtered rows with camera, mode, frame and verdict; spreadsheet-like formulas in strings are protected. **Show lost tracks** includes temporarily missing tracks.

**Tracking → Motion** uses global Hungarian assignment by distance/area change within the same algorithm/class/label. **Predict motion** estimates center velocity to retain identity during crossings/brief missing frames. Match radius bounds distance from predicted center; area changes above 4× are rejected. Confirm defaults to two observed frames. Keep lost controls missing history. Exported coordinates remain observed, not predicted.

**Reset tracks / counts** starts a counting session and drops tracks; IDs continue increasing throughout the camera session. Identity is cameraId + ID. This is a 2D motion tracker without appearance ReID, ByteTrack or BoT-SORT. Occlusion/merged detections, abrupt direction changes or excessive displacement can change IDs.

Limits: 300 detections/frame and 600 tracks/camera including lost history. Feed loss beyond 1.5 seconds clears tracks and displays Waiting; new frames resume processing. One source's failure does not stop others. Model/template faults appear on that camera while other algorithms continue.

**⇩** exports all camera snapshots as JSON. Project runtime `vision.<cameraId>.Objects` contains cameraId, state, frameId, capturedMonotonicMs, errors, detections and tracks. Gate automation on `ready`. Runtime results are not persisted. `Vision.Cameras` stores per-project configuration and the per-camera startup preference.

Boxes remain in **processed-image pixels**. Valid mapping adds `worldValid`, `worldXmm`, `worldYmm` and `worldCoordinateTarget`. Coordinates are planar; they do not send robot commands automatically. Legacy conveyor integration remains in Shared source.

## Line crossing counts

Open **Tracking → Counting**:

1. Enable Count crossings, choose a detector and optional label. Enable that detector and Track objects in Motion.
2. Choose Vertical/Horizontal and a percentage position, or **Place line on image** and click. Esc cancels. Keyboard entry is available. Coordinates follow ROI/rotation/undistort.
3. Choose Both/Forward/Reverse. Forward is left → right for a vertical line, top → bottom for horizontal; Reverse is opposite.
4. Set Dead band in px to suppress jitter. A confirmed center must be observed outside both sides. Each ID counts at most once per track lifetime. Each camera has its own Forward/Reverse totals.
5. **Export counts…** saves camera, line configuration, totals and the latest 100 events as JSON.

Review retains totals without counting; stop retains the last totals for export. Starting from Stopped, Reset tracks/counts, source/dimension changes or detector/tracker/line changes begins a new `epoch`. Name/FPS/Inspect edits do not. Resume, feed loss and video loops clear track history but keep totals; a returning part with a new ID can count again. Disable Loop video for single-pass statistics.

Inspection's G-Script prefix provides:

- `.CountReady`: 1 only when live with valid counting configuration; 0 during Review/stop/wait/error or missing detector/tracking.
- `.Crossed`, `.Forward`, `.Reverse`: cumulative session counts retained on stop/Review; unlike `.Count`, these are not frame detection counts.
- `.Objects`: JSON `countReady` and `counting` with state, epoch, total, forward, reverse, events. Totals/IDs use strings to preserve integer precision.

Events contain sequence, trackId, frameId, monotonic time, direction, label, algorithm, px center and valid mm coordinates. Deduplicate by **cameraId + epoch + sequence**; reset the consumed sequence for a new epoch. Only 100 events are retained; a first sequence beyond last-consumed + 1 means lost events. Snapshots publish immediately on count changes. This bounded observation history is not an acknowledged pick queue or durable restart storage.

## Measure belt travel with a webcam

In **Tracking → Belt**, click **Save markers…** to print unique `BELT-` QR labels.
With the conveyor stopped, attach them securely in a line on the moving belt,
clear of the parts. Keep the white borders visible. Space them so that the next
label is fully in the camera image before the previous label leaves it. Use each
ID once on the belt. Check coverage over a full belt revolution.

1. Open the named USB webcam. In **Camera setup**, keep the marker lane in the
   region of interest. Map the marker plane to conveyor millimetres with **+X**
   along travel. Set the coordinate target to `conveyor0` for tracking ID **0**,
   or match your own ID. Verify the plane at the actual label height. If parts
   need a different calibration plane, use a separate camera for their positions.
2. In **Tracking → Belt**, set the same **Tracking ID** and enable
   **Track belt markers**. Set **Lane Y (mm)** to the centre of the marker line
   and **Width (mm)** wide enough to cover the label and its white margin.
   The marked strip is excluded from part detection. Keep the robot's pickup
   bounds clear of this strip. Marker boxes appear in yellow. The display shows
   the signed measured travel in **mm** and recent speed in **mm/s**. **Zero
   display** only changes the displayed origin. The belt's markers are reserved
   from QR object results when the feature is enabled.
3. Test with the robot idle. Compare the display with two distances measured
   independently on the belt. Stop and restart the belt drive and confirm that
   the speed drops to zero while a label stays in view. Run through several
   handoffs between labels.
4. In **Automation Setup → Conveyor robots → Workers**, enable **Upstream
   camera** and use that tracking ID. In **Calibrate → Input · Webcam travel**,
   enter the two distance checks and press **Apply**. This sets the conveyor
   direction to +X. Complete the camera, robot-frame and timing checks as usual.
   Start the belt-measurement webcam before running the program.

G-Script uses the existing `PvisionConveyor` binding and reports
`MotionSource = Webcam` on a compensated claim. Camera variables appended
to the copied prefix are `.BeltReady`, `.BeltState`, `.BeltTravelMm`, and
`.BeltSpeedMmS`. Read distance and speed only while `.BeltReady = 1`.

A missing mark, a duplicate ID, a handoff without a shared observation, or stale
camera data interrupts pickup tracking. After an observation gap, the display
counts new measured increments and excludes unobserved travel. Clear the belt,
reconcile any held part, and reset the shared queue before resuming a pickup
program. The measurement follows the belt surface. Check for part slip at
production speed. Output pocket phase still uses its existing source.

## Camera Setup

Select **Setup** on a camera card in **Devices → Cameras**. The editor opens in
the main workspace and uses the current device session. Switching cameras
preserves each camera's unapplied edits during the app session.

- **Source**: name, source type and address/device. Shared source setup opens the existing Current camera configuration, without copying its calibration to other sessions.
- **Image**: Max FPS, USB capture size, rotation, flips and ROI. Apply geometry before selecting ROI. Full image → Apply restores the selection canvas. Apply/Discard manages edits; Esc cancels tools.
- **Lens**: set inner chessboard corners and square size in mm; capture 8–30 varied positions/angles, then Calibrate → Apply. Background calibration applies undistort before rotation/flips/ROI. Physical dataset accuracy still needs acceptance.
- **Coordinates**: Start the camera. Use **Pick point** for each of at least four
  well-spaced marks on the working plane. Enter the measured XY in mm or align
  the tool tip with the mark and use **Read robot XY**. This reads the selected
  robot without moving it and fills the selected row. Use manual entry for a
  conveyor frame. Choose **Calculate mapping**, compare **Test point** with a
  separate measured mark, then **Apply**. Fit RMS describes only the fitted marks.
  Editing the points requires a new calculation before applying them.

Preview supports Fit, 1:1, wheel zoom, drag pan, Freeze view, Snapshot and Enlarge. Unsupported source settings are hidden; driver-specific exposure/gain controls are unavailable.

Each camera stores its own geometry/lens/mapping. Source/capture-size changes clear lens/mapping; rotation/flips/ROI/lens changes clear mapping. Incorrect lens dimensions block detection; incorrect mapping dimensions prevent mm output. Unapplied edits/calibration images remain in memory.

## Program G-Script

**Inspect → Copy G-Script** generates a loop with the correct camera ID. Configure source/detectors first. `PvisionStart` starts acquisition; `PvisionWait` awaits a fresh frame with timeout; `PvisionRead` snapshots results; `PvisionObject` reads detections. Results become variables without JSON parsing. The editor provides completion/signature help.

Use `PvisionRead` to check the latest snapshot without waiting. `Ready = 1`
means the detector returned a fresh, usable result. `Count = 0` can be a valid
empty scene. If `Ready = 0`, read `Reason` and check the camera tile. With
`PvisionObject`, use `Found` for the index and `WorldValid` before reading X/Y
in mm. Use `AngleValid` and `AngleAxial` before deriving any wrist settings.

Use `PvisionClaim` → process → `PvisionComplete` for exclusive confirmed tracks. `PvisionRelease` returns an unprocessed part. Claims require recent observed confirmed tracks and valid mm mapping. Tokens belong to the run/camera; every thread needs a separate result prefix. Stop/fault/expiry invalidates tokens and does not reassign uncertain parts.

Review, wrong-revision, faulted or older-than-1000-ms frames are rejected. Wait is not a hardware trigger. Program templates cover trays/conveyors; `visionPick` checks robot frame/bounds, `visionRefresh` retains identity, `visionConveyor` compensates encoder travel. See [pick & place](object-detector-pick-place.md), [shared conveyor calibration](automation-calibration.md#one-camera-multiple-robots-one-conveyor) and [command rules](gscript-runtime.md#object-detector-multiple-cameras). Legacy conveyor calls remain `PcaptureAndDetect`/`PclaimObject`.

## Processing and tests

Each session has its own QThread, acquisition timer, engine/model/template cache and tracker. Shared feeds enter a locked one-frame mailbox with an independent copy. Old frames are not queued; each worker has one result awaiting UI consumption. Configuration changes increment revision and discard stale results. Acquisition, inference and matching run outside the UI; backend buffering remains device-dependent.

Run `python tools/run-tests.py --test multi_camera_vision`. `DELTA_YOLO_TEST_MODEL` optionally supplies a compatible ONNX model for actual inference. Tests cover 16 file sources, fault/stop isolation, mailbox/backpressure, revisions, shared/lost feed, tracker lifecycle, templates, circles, YOLO decode and persistence. `tst_multi_camera_vision --preview` opens two virtual cameras; `--counting-preview` adds line-crossing parts without robot commands. Counting tests cover assignment/crossings, missing frames, hysteresis, directions, identity, labels/faults/Review, bounded history, reset and runtime variables.

## Limits

Implemented features include multiple sources, Blob preprocessing, 2D detection, templates/ONNX, Review, motion prediction/counting, lens/planar mapping, quantity inspection, recipes and results. OCR/non-QR barcodes, segmentation/pose/depth, invariant templates, appearance ReID, hardware synchronization, general camera reconnect and batch dataset evaluation require further modules. Shared conveyor pickup uses the calibrated runtime bridge; snapshots alone do not enroll parts into a pick queue. Multiple physical USB/RTSP cameras and physical lens/mapping accuracy still require acceptance.

Algorithm references: [OpenCV thresholding](https://docs.opencv.org/4.x/d7/d4d/tutorial_py_thresholding.html), [morphology](https://docs.opencv.org/4.x/d9/d61/tutorial_py_morphological_ops.html), [HSV inRange](https://docs.opencv.org/4.x/da/d97/tutorial_threshold_inRange.html), [Ultralytics tracking](https://docs.ultralytics.com/modes/track/). These describe the platforms; implemented scope is stated above.

## Angle and QR

Enable **QR** and/or **Angle** in Detect. [OpenCV QRCodeDetector](https://docs.opencv.org/4.x/de/dc3/classcv_1_1QRCodeDetector.html) decodes multiple labels. Only decoded labels become QR objects; changed payloads start new UIDs even at the same location. QR is not a general barcode reader. The pickup point is the label box center; validate its offset to the real grasp point.

Angle measures a Blob long axis (aspect ratio at least 1.2) or directed QR edge. Blob axes have 180° ambiguity unless a validated direction method such as Wide end distinguishes the ends. Nearly square/round blobs, axis-aligned YOLO boxes and ordinary templates do not provide native angles. Geometry is not guaranteed grasp orientation. XY mapping transforms the local axis; invalid mapping leaves AngleValid=0. W/U/V are joints; calibrate Angle → W.

Tooltips, exported objects and G-Script Read/Object/Claim include angle, validity, axial ambiguity, area and code. Refresh uses the latest same-UID metadata; lost/changed values cannot retain earlier valid flags. Freshness/replay checks still apply. QR processing does not synchronize exposure and encoder; Orange Pi timestamps remain arrival times.
