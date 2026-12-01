# Spoon packing: 2 robots, 2 belts, 2 encoders, 1 camera

Configure through **Program → Create → Automation setup → 17 · Multiple robots**. Workers and Output contain the cell settings; hover over fields for details.

Loose spoons travel on belt 1 through one camera. The upstream robot picks eligible spoons when available; remaining spoons continue to the downstream robot. Both place correctly oriented spoons at taught points inside fixed, evenly spaced boxes on moving belt 2. One robot owns each spoon claim and each box-pocket claim.

## 1. Confirm the physical cell

This configuration places **one spoon at one location per box**. Every pocket must contain a fixed box that cannot slip. Two encoders measure actual belt travel, including speed changes/stops. The camera observes belt 1 only; belt 2 needs no target camera.

Each robot requires enough rotary capability to orient the spoon. **W/U/V are joint angles**, not yaw/pitch/roll. Select actual axes and calibrate spoon angle → W; never copy an image angle directly into W. This guide uses W with taught U/V. XYZ-only robots require an appropriate rotary mechanism.

Spoons must be separated with distinguishable heads/handles. Reflective spoons require stable lighting, glare control and sufficiently short exposures. Ambiguous, overlapping or poorly segmented parts must not be picked using guessed orientation. Accept the detector using real product images.

Separate both robots' motion volumes across both belts. UID/pocket locks do not check collisions. Confirm **Separate workspaces** only after checking robot, tool, cable and transfer envelopes. Verify machine interlocks, guards and emergency stops on the real cell.

Missing/displaced boxes, multiple positions per box or returning full boxes require extra presence/exchange signals and state logic. An encoder alone cannot prove that a box is present/empty. Each new pocket is assumed to contain a fixed empty box supplied by the machine.

## 2. Devices and coordinates

| Device | Example ID | Role |
|---|---|---|
| Upstream robot | `robot0` | Separate R0 pickup/place region |
| Downstream robot | `robot1` | Remaining spoons in R1 |
| Camera | `spoons` | Belt 1 only |
| Spoon encoder | `encoder0` → tracking `0` | Travel of observed spoons |
| Box encoder | `encoder1` → tracking `1` | Box position/velocity |
| Spoon-belt relay | `robot0`, `M03 D1` / `M05 D1` | Belt 1 ON/OFF |
| Box-belt relay | `robot0`, `M03 D2` / `M05 D2` | Belt 2 ON/OFF |
| R0/R1 grippers | Each robot's D0 | Independent hold/release and feedback |

Ports/commands are **examples**; replace them with actual wiring and firmware commands. Grip feedback must come from a driver/adapter-updated Boolean, e.g. `robot0.GripOK`. A variable name alone does not provide a sensor.

Establish two fixed belt frames:

- **C1**: Z=0 at spoon contact, X across belt, Y along positive travel. Camera maps pixels → C1; each robot has C1 → Rn.
- **C2**: Z=0 at the placement contact **inside the box**, X across belt, Y along positive travel. Measure separate C2 → Rn transforms.
- The reference box's placement point is C2 `(Reference X, Reference Y, 0)`. Mark a fixed mechanical datum so an empty box can be aligned before each session.

```mermaid
flowchart LR
    CAM[Belt 1 camera] --> Q[Spoon UID, position, direction]
    E1[Encoder 1 / tracking 0] --> Q
    Q --> R0[Robot 0 claims spoon and pocket]
    Q --> R1[Robot 1 claims spoon and pocket]
    E2[Encoder 2 / tracking 1] --> P[Box pockets: pitch, datum, claim]
    P --> R0
    P --> R1
    R0 --> OUT[Oriented placement in moving boxes]
    R1 --> OUT
```

Allocation follows region/availability, without forced R0/R1 alternation. A part outside R0's region or arriving while R0 is busy may reach R1. This is regional dispatch, without whole-line schedule optimization.

## 3. Create the cell and connect

1. Create a dedicated cell, e.g. `Spoon packing`. Save and Export cell for an initial backup.
2. Connect both robots in Devices. Select actual models, axes and XYZ/WUV limits. Check Home, jog, position and gripper ON/OFF at low speed. Verify individual grip/release feedback.
3. Connect both encoders. Assign tracking 0 to the spoon encoder and tracking 1 to the box encoder. Do not bind both to one encoder.
4. Test belts separately: each ON/OFF controls the intended belt and does not increment the other encoder. Keep belt outputs separate from grippers.
5. Add one Object Detector camera with a clear ID/name. Camera Setup selects the physical source, capture resolution and ROI. Set focus/exposure on the device or its supported source controls, then Apply and verify Live.
6. Open Automation setup → **17 · Multiple robots** with Logic preview enabled. Open the [starter recipe](examples/spoon-two-belts.recipe.json). It has no calibration evidence and imports disarmed.

**Help → Spoons → moving boxes → Use recipe** opens the starter in the selected cell with Logic preview. Stop programs first. Example IDs, poses, speeds and ports are placeholders; assign actual camera/feedback and measure all frames/bounds.

## 4. Configure the recipe

### Workers

Enable **One camera · shared conveyor**, **Align part direction** and **Distinguish head / handle**. Add exactly `robot0`/`robot1` with actual axis counts. Worker fields selects the columns being configured:

| Group | Fields | Measurement |
|---|---|---|
| Pickup | Min/Max X/Y, Pick lead | Robot-frame pickup bounds; claim-to-held time |
| Place | W/U/V, Place min/max X/Y, Claim → release | Final orientation/bounds in robot frame; time includes source wait, pickup, transfer and release |
| Tool | ON/OFF override, Grip override | Individual commands/feedback |

Bounds must stay inside the robot's reachable, clear envelope, including approach/retraction. Predicted positions at both ends of each lead interval must remain in bounds. Underestimated lead permits unreachable jobs; measure trial cycles and include observed timing variation.

Queue travel spans camera ROI to the last robot's pickup-region end. Queue age covers travel at the lowest speed; aged parts are excluded. Identity tolerance must exceed measured tracking error and remain below half the minimum spoon spacing.

### Pickup

Select `spoons`, the validated algorithm and spoon class. Use tracking 0, with travel direction in **C1**, usually `(0,1,0)` after verifying encoder sign. Do not enter R0 travel direction here; each worker transforms it independently.

### Output

Enable **Moving fixed-pitch boxes** and set:

- **Box pitch**: measured mm between corresponding points on adjacent boxes.
- **Reference X/Y**: C2 placement in the reference box. Z=0 is inside-box contact, not the bare belt surface.
- **Tracked travel**: datum to the downstream robot's placement-region end. At most 4096 pockets are retained in this window.
- **Maximum speed**: accepted box-belt speed limit. Excessive jumps/speed, reverse travel or missing samples invalidate phase.
- **Output conveyor**: tracking 1 and C2 direction, usually `(0,1,0)`.

Reference encoder is the calibration datum. At session registration, the current encoder reading with the empty box aligned to the **mechanical datum** becomes the runtime datum. No old-count reset is required.

Enable Generate belt controls when software controls the belts. Set Input/Output device and ON/OFF commands. Robot relays use matching `M03 Dn` / `M05 Dn` or firmware-specific `M6 Dn`; both belts and grippers need distinct channels. `conveyorN` controllers use `M311 speed` / `M311 0`. Encoders still supply actual velocity.

Start with Run until stopped disabled and a small Cycles count. After acceptance, enable continuous waiting through ordinary spoon/box gaps. Logic preview always remains bounded by Cycles.

## 5. Calibrate in order

Open Calibrate. Teach fits the model; Check is independent evidence. Use product tolerances, without widening them to obtain ✓. Solve → Apply each item. Apply sends no motion/output. Capture copies reported readings; independent references must be measured separately.

### A. Joints, tools and I/O

1. Sweep each used W/U/V joint separately, other joints neutral and XYZ fixed. Measure a marker to solve rotation axis/center/command scale.
2. Measure TCP at several poses. Controller XYZ must represent the Cartesian wrist datum; avoid double TCP compensation.
3. Test actual grip/release outputs against feedback 1/0. Measure hold/release settling at operating pressure with real products.
4. Teach each robot's Place in a stopped box, with final W/U/V. Different robot mounts can require different joint commands for the same final spoon direction.

### B. Camera · Conveyor (C1)

1. Correct lens distortion in Camera Setup. Teach at least four non-collinear pixel–C1 references across the spoon contact plane; use at least two independent Check points.
2. Solve the homography. Target must be `conveyor0`, not `robot0`.
3. Check center/grasp-point error at ROI corners. Tilted cameras use this planar map; other heights/planes need new measurements.

### C. Input · Encoder / Delay

1. Stop a marker at at least three raw readings and measure C1 position. Check at least two other positions. Apply solves raw → mm and direction.
2. Verify production travel increases tracking and moves along the configured C1 direction. Reverse once in the appropriate configuration; avoid double inversion.
3. Measure image-to-part longitudinal error at several speeds to solve Delay. Check independently; do not insert a guessed delay into pickup code.

### D. Conveyor → R0/R1

Stop belt 1. For each robot, measure at least three non-collinear C1 XYZ → robot TCP XYZ pairs and two independent Check points. References near both robots must share **one C1 origin**; the camera need not see the downstream pickup region.

The transform is a rigid 3D rotation/translation. Tilted mounts are supported when the normal remains approachable from robot +Z. Position, velocity and normal transform per robot; W/U/V are taught separately.

### E. Output · Encoder / Output → R0/R1

Measure the box encoder in **C2**, independently of the source encoder. For each robot, measure three C2 XYZ → TCP XYZ pairs and two Check points. C2 Z=0 is the inside-box spoon contact plane. Do not copy the source frame.

No output camera/image Delay is needed because pockets derive from encoder data. Gripper release latency still belongs in trial timing and Claim → release.

### F. Box pitch / datum / Fixed boxes

1. Align box 0 to the fixed datum, stop and record **calibrated encoder mm with tracking direction applied**.
2. Repeat for boxes 1/2; check at least two other boxes. Enter `Box index, Encoder mm`, without raw counts.
3. Solve `encoder = index × pitch + datum`, then Apply. Excessive error requires checking pitch, fixtures and belt/encoder slip.
4. Fixed boxes verifies box presence, fixation, one spoon/box, repeatable datum alignment and tested moving release. These are operator-provided checks; software does not sense box presence.

### G. Spoon angle → W per robot

Enable **Blob + Angle** in Object Detector. Set **Angle direction → Wide end** for the spoon head. For bowl suction use **Pick at → Wide end**; the cross marks pickup, the arrow marks head direction. For a center-grasp mechanism retain Centre and check contact.

Wide end compares silhouette ends. Similar ends or nearly round parts do not yield valid direction. Standard YOLO boxes/templates do not provide directed spoon orientation. They cannot replace this step. Unstable silhouettes require better lighting/feed or a suitable directed marker/pipeline.

For **R0/R1 · Conveyor angle → W**, enter spoon angles **in C1** and teach each robot's W. Use at least three Teach/two Check observations, including reversed head/handle and angular boundaries. Unwrap consistently and verify the entire used joint range. The linear fit is valid only in the accepted range; it is not general inverse kinematics.

### H. Trial

Start one robot slowly. Measure Target–Actual at pickup/place locations, bounds and spoon angles. Include moving-box placement at production speed, head/handle direction and inside-box position. Then run both robots and increase speed/density gradually.

Safe Z/Approach must clear spoons, box walls and fixtures across the compensated envelope. Conveyor-following and normal approach/retraction must remain inside accepted geometry.

## 6. Generate and operate

Save the recipe and confirm required calibration items show ✓. Disable Logic preview, review G-Script and Create programs. Belt controls generate five programs:

| Program | When to run |
|---|---|
| Register empty box phase | Reference box aligned; belts/workers stopped |
| Start belts | After successful phase registration |
| Stop belts | Switch off the configured belt channels |
| robot0 | R0 production worker |
| robot1 | R1 production worker |

Run preparation/belt actions separately. The production job selects **only the two workers**. Operate blocks mixing preparation with production and supplies a correction in the tooltip.

For every session:

1. Stop belts/workers and reconcile held spoons/filled boxes. Clear the **entire source belt**, including off-camera sections. Supply empty boxes; do not resume an interrupted physical cycle automatically.
2. Align an empty reference box to C2 datum. Confirm upcoming pockets contain correctly fixed empty boxes.
3. Ensure source belt/image has no old spoons/tracks. Registration starts the camera, waits for an empty result, then resets the shared queue; workers rebind frame/queue. Empty images cannot prove off-camera sections are clear.
4. Run Register empty box phase alone. It checks empty source results, resets the shared queue, clears the old box ledger only with no workers/leases and registers the current encoder. It does not move belts. Encoder samples must be fresh and stationary for at least 100 ms. Resolve any failure before continuing.
5. Run Start belts alone. Check both encoders and camera Live. Startup is blocked without phase or a live source camera.
6. In Operate, select only R0/R1 and save a named job. Start runs workers concurrently. Commission one worker first if needed; normal completion does not invalidate phase for the next worker.
7. Watch filled boxes, Reserved/Missed/Uncertain tooltips, stable UIDs, empty QueueFault and camera Ready. Inspect actual products as well as software counts.

Recipe/camera/encoder/tool changes can invalidate evidence. Recheck marked items and regenerate. Do not edit sealed generated code to bypass admission checks.

## 7. Faults and recovery

| Situation | Software behavior | Operator action |
|---|---|---|
| Normal spoon/box gap | Workers wait | Check prolonged supply gaps; phase can remain valid |
| Ambiguous direction | No claim when head/handle distinction is required | Inspect mask, lighting and overlap |
| R0 busy/part leaves R0 | R1 can claim while region/age/travel remain valid | Monitor missed parts; measure cycles before increasing throughput |
| Another robot owns a box pocket | No duplicate allocation | Preserve locks; do not edit variables to bypass them |
| Leased pocket leaves bounds | Refresh/complete fails; no stale placement | Stop and reconcile held spoon/box |
| Box encoder loss/reverse/jump/overspeed | Phase and claims invalidated; placement blocked | Stop, inspect encoder/mechanics, realign/register |
| Source camera/encoder loss | Claims blocked; untrustworthy queue faults | Stop and clear the whole source belt before reset |
| Worker interrupted/lease expires | Uncertain pocket quarantined | Reconcile part/box; no automatic retry there |
| App restart | Phase/queue/leases are not restored | Complete new-session preparation |

Stop / F8 performs a controlled cell stop. Configured relay belt OFF commands are registered with the broker; a held gripper retains state for reconciliation. Stop belts controls belts only; use Stop cell and the machine's emergency stop as appropriate.

After faults, reconcile checkpoints/held parts in Recovery, acknowledge/reset and prepare a new session. The old ledger cannot prove boxes empty. Unfilled pockets leaving the region increase Missed; empty-box rejection and downstream quality checks belong in the actual machine design.

## 8. Acceptance and simulation

Define measurable pickup/place/angular tolerances, both belt speeds, spoons/minute and acceptable empty-box/error rates. Test each robot and both together using independent references, real orientation/speed/density variation and at least one continuous 100-spoon batch per acceptance condition.

Software tests run **generated G-Script through the real VisionScriptBridge**, two mock robots, one source frame/result feed and two encoders. They check moving pickup/place coordinates, W at grip/release, exclusive part/pocket UIDs and box encoder loss before release. Eight synthetic silhouette directions check head/handle; 10,000 belt updates check bounded ledger history.

With the development Qt/OpenCV environment:

```sh
python3 tools/run-tests.py --test automation_setup --test multi_camera_vision --test gscript_runtime --jobs 3 --report build/spoon-cell-tests.json
```

Logic preview checks bounded control flow without motion, I/O or camera/encoder reads. It does not replace integration tests. Feeder → Tray and Conveyor → Box GUI scenes each model one robot; this two-robot cell currently runs through the test runner without a dedicated GUI scene.

Synthetic evidence cannot certify Delta X S kinematics, actual SYNC latency, collisions, reflections or pneumatic response. Physical rotary capability, I/O wiring and acceptance still need verification before production.

## 9. Features added while developing this guide

| Requirement | Added capability |
|---|---|
| Moving output with one camera | Fixed-pitch pockets derived from the separate box encoder |
| Shared placement by two robots | Atomic claims, owner tokens, complete/release and quarantine |
| Two-belt calibration | C2 encoder/frame per robot, pitch/datum and Check |
| Directed spoon orientation | Wide-end direction/grasp point, C1 angles and per-robot Angle → W |
| Restart datum alignment | Session phase registration without mandatory counter reset |
| Continuous operation | Wait through normal source/box gaps until stopped |
| Relay belt control | Start/Stop programs, channel separation, broker OFF on controlled stop |
| Operational reconciliation | Filled count, reserved/missed/uncertain tooltips, epoch and journal |

This guide supports configuration and acceptance planning. Calibration checkmarks do not replace the physical conditions in section 1 or hardware acceptance results.
