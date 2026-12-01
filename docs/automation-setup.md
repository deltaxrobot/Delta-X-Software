# Automation Setup

Open **Program → Create → Automation setup** and select a template. Tabs show only relevant settings. Setup generates G-Script for review without running the robot. Update calibrated production logic through the recipe, then regenerate to retain its calibration binding.

Use **Compose…**, or **Program → Create → Workflow Composer…**, to combine operations into a custom workflow. The [Composer guide](workflow-composer.md) covers workers, branches, signals, loops and procedures. The 20 templates below are reusable operations.

## Setup

1. In **Cell**, choose the robot, **3–6 axes**, Cycles, Safe Z, speeds and timeouts. Keep **Logic preview** enabled initially.
2. In **Pickup / Output**, enter robot-coordinate poses: XYZ in mm; W/U/V are individual joint angles. For trays, set rows, columns, layers and pitch. Safe Z must clear all operation points and tray layers.
3. In **Object Detector**, configure the camera, algorithms and tracking. Calibrate pixel → mm into `robotN`, or the shared Conveyor frame for Multiple robots. Select the camera and pickup region in the recipe. The program claims a UID, refreshes before contact and completes after pickup.
4. Choose a configured **Tracking / encoder ID** and travel direction in the required frame. This is a tracking ID, not a conveyor port number. Input/output belts may use different encoders.
5. In **Tool / I/O**, enter actual ON/OFF commands and feedback: `1 = held`, `0 = released`. Commands go to that program's robot. Presets include `M03/M05` for the legacy UI protocol and `M3 Dn/M6 Dn` for Delta X3; match your firmware/port. **Timed grip** waits for settling without confirming pickup.
6. Review **G-Script**, then **Create programs**. New programs appear in Program; existing editor drafts are preserved. Logic preview exercises branches without camera requests, outputs, motion, kinematics or collision simulation.
7. Open **Calibrate**, complete Teach / Check / Apply and measured Trial results. Disable Logic preview and generate live programs only when required evidence meets tolerance. See [calibration](automation-calibration.md); there is no self-certification checkbox.

**Save / Open** exports/imports recipe JSON, including six-axis poses, tray matrices, bindings, tool, routes, workers, waypoints and Teach/Check evidence. Imports always enable Logic preview and remove motion approval. The project also retains the draft. On another machine, remap cameras, encoders and I/O, and revalidate calibration.

## Operation library

| # | Template | Configuration and behavior |
|---|---|---|
| 1 | Fixed pick & place | Pickup/place poses, tool and cycles; transfers through Safe Z. |
| 2 | Tray / grid | Iterate input columns → rows → layers; stop at capacity without wrapping. |
| 3 | Random stationary pick | Camera, pickup region, algorithm, class and confidence; claim a stationary part. |
| 4 | Moving conveyor pick | As #3 plus encoder; refresh position/velocity before approach and contact. |
| 5 | Moving target place | Fixed pickup; claim a detected empty pocket on moving output. |
| 6 | Conveyor to conveyor | Claim a part and an empty pocket through two cameras and independent encoder bindings. |
| 7 | Class sorting | One Destinations row per class/place pose; unknown classes stop before pickup. |
| 8 | Inspect / reject | One part in ROI with inspection enabled; destination rows are OK and NG. |
| 9 | Orient parts | At least four axes; native Blob/QR angle or UID-linked adapter. Calibrate Angle → W and teach destination joint angles. |
| 10 | Space / singulate | Place into spaced output fixtures/slots, detected as empty and tracked by encoder. Does not create spacing on an unmarked belt. |
| 11 | Count / group | First-row Qty defines group size; fill the output tray. Output Ready must transition 1 → 0 → 1 between groups. |
| 12 | Mixed kit | Class, quantity and destination per component. Qty > 1 repeats one pose, suitable for a bin; separate pockets require Qty = 1 rows. Kit-change handshake. |
| 13 | Pattern packing | Vision pickup into output rows/columns/layers; capacity overflow is rejected. |
| 14 | Machine tending | Ready + Done=0 → load → Start → Done=1 → unload to the first destination. The machine must reset Done before the next cycle. |
| 15 | Light assembly | Sequential input tray pickup into Destinations/Qty fixtures; position control without force control. |
| 16 | Multiple suction cups | 2–8 independent channels: sequential pickups, then sequential releases. Per-cup TCP XYZ compensation uses measured W/U/V geometry; input capacity must suffice. |
| 17 | Multiple robots | 2–8 workers. One shared camera/encoder with Conveyor → robot frames, or separate cameras/encoders. Individual bounds, six-axis destination poses and tools. Encoder -1 allows stationary pickup in separate-camera mode. |
| 18 | Multiple cameras | Input camera → pocket camera → post-placement camera, requiring a fresh frame, Pass=1 and Count=1. Three separate camera/ROI sessions. |
| 19 | Code / order routing | Native UID-linked QR, or external Code + UID; route each code to a place pose. Incorrect UID/unknown code stops before motion. |
| 20 | Path process | 2–500 XYZ/W/U/V waypoints. Approach the first, optionally Activate tool, follow the path, deactivate and retract to Safe Z. Position-controlled processing/dispensing. |

Blob, Circle, Template, YOLO and QR must already be enabled/configured on the selected camera. Setup does not train models or create image templates. Output vision must detect **empty pockets** in a different session from pickup; each worker holds one claim per session.

## Multiple devices

In #17, each Workers row owns a robot. Blank ON/OFF uses common tool commands; held/released feedback needs robot-specific variables or Timed grip. Pickup contains shared algorithm/confidence/class settings. Each worker uses the recipe's Cycles and becomes a separate Program.

**One camera · shared conveyor** calibrates camera/encoder once in Conveyor coordinates, then measures a 3D transform to each robot. The queue retains UIDs outside the image and supplies eligible parts to available workers. See [shared calibration](automation-calibration.md#one-camera-multiple-robots-one-conveyor).

Robot motion volumes must be physically separate. The confirmation is required because dynamic collision avoidance and overlapping-zone scheduling are unavailable. Separate-camera mode does not merge UIDs between cameras. The checkbox does not replace interlocks.

Live generation checks mapping, tracking, algorithms, inspection and calibration. Run rechecks device configuration and the source checksum; edited generated programs must be regenerated. The bridge checks fresh frames, UID/claim, robot frame, encoder age and lease. Missing/stale data or an out-of-bounds position faults the cycle.

## Faults and observations

- Pickup retries are bounded. Failed grip switches OFF and retracts before retry; exhaustion stops. Release confirmation has a timeout.
- Missing parts, unknown routes, incorrect UIDs or absent machine acknowledgements do not cause infinite retries.
- A fault after pickup, such as output encoder loss, does not release into an unknown destination. Reconcile the actual part/tool state. A fresh Run begins at entry; it does not resume the transfer.
- `Auto_<recipeID>_R<robot>.State`: 0 initialization, 1 acquisition, 2 pickup/path, 3 placement, 4 machine wait, 5 complete. Faulted workers retain the latest step and report the reason.
- `Completed` counts successful placements (two per machine-tending cycle), or completed paths in #20. `SourceIndex`/`DestinationIndex` track used pockets.
- Orient: enable Blob/QR **Angle**, leave adapter fields blank, calibrate Angle → W and regenerate. Blob has 180° ambiguity; nearly square/round parts have no valid angle. Mapping converts the angle into the robot frame. QR angle follows the label edge; its box center requires a verified tool offset to the real part.
- Code routing: select QR, leave adapter fields blank, configure routes and test reference labels. Code/Angle belongs to the claimed UID. External adapters require both data and UID. QR does not provide all barcode formats or 3D pose.
- `vision.cycle` records claimed/completed/released/expired/abandoned/quarantined. Completed acknowledges the script's claim handling, not placement. `automation.cycle` records gripped/placed, UID, robot, owner, cycle, checksum and `sensor`/`timed`/`dry-run` evidence. Path processing uses program state/logs. Logs do not automatically resume after power loss.
- `qualityVariable` and `commissioned` are legacy JSON compatibility fields; native results and checked measurement records determine inspection/readiness.

## Verification

`tests/automation_setup` covers all 20 generators, analysis, JSON round trips/disarming, invalid settings, six-axis workers, independent encoders, dialogs and camera checks.

`tests/gscript_runtime` runs all templates in Logic preview and with device mocks, including retries, robot routing, cup order and six axes. Real bridge tests use synthetic frames/encoders for two belts, three cameras, expired encoders, incorrect UIDs, unknown classes and NG branches.

`tests/cli_integration` opens Automation Setup in RobotWindow, creates two workers, retains editor drafts and runs preview without hardware commands. Software tests do not replace physical acceptance.

## Two robots, two belts, one camera

For #17, enable **One camera · shared conveyor**, then Output → **Moving fixed-pitch boxes**. The box belt uses a second encoder, measured pitch and mechanical datum without a target camera. Teach separate source/output frames per robot. Direction alignment, head/handle distinction, continuous running and optional relay/controller belt programs are available.

Generate Register empty box phase, optional Start/Stop belts and robot workers. Preparation programs run separately; the production job selects workers only. Runtime phase registration uses the current encoder reading without resetting to the old calibration count. Every new pocket must hold a fixed empty box; returning full boxes require additional observation/exchange. See the [spoon line guide](spoon-two-belts-operator-guide.md).
