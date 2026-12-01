# G-Script Runtime Operator Guide

This is the canonical guide for new G-Script programs. In Delta X Software, open **G-Script -> Help** to view it inside the application.

For executable examples of the built-in commands, start with the
[G-Script command tour](gscript-command-tour.md). It separates software-only
examples, isolated hardware-contract tests, and read-only robot queries.

Commissioning-ready examples are in `script-example/multi-robot-sorting/` in both the source tree and release package. Open `00-vision-tracking`, `10-robot0-type0`, and `11-robot1-type1` in three separate G-Script threads.

For retries, worker handoffs and current limits, see [complex automation](gscript-complex-automation.md).

## 1. Scope

The desktop companion `delta-x-cli` uses the same G-Script worker and connected
devices as Code Run. With Delta X Software open, use
`delta-x-cli run program.gcode --project project0 --thread 0`. It waits for the
result and supports Ctrl+C, `status`, `stop RUN_ID`, `--timeout` and `--json`.
See [Command-line G-Script execution](cli.md) for the complete guide.

G-Script orchestrates robots, conveyors, encoders, cameras, tracking, and I/O devices. Robot firmware remains responsible for motion interpolation. PLC, STO, E-stop, and safety circuits must operate independently of G-Script.

The application analyzes every program before execution. Structural errors, invalid canonical primitive arguments, unresolved control flow, unknown `M98` macros, and malformed device names block execution. They never fall through to the generic G-code path or reach a default robot.

## 2. Minimal program

```gcode
SELECT robot0
G28
G01 X0 Y0 Z-100 F500
delay(200)
```

Call built-in commands as standalone statements with `name(arguments)`, including `()` for commands without arguments. The existing `M98 Pname(...)` form uses the same command implementation and remains supported. Both forms can appear in the same program or after an inline `THEN`. A user-defined `FUNCTION` takes precedence over a built-in with the same name for a direct call. Use `M98 Pname(...)` to select the built-in explicitly in that case. Keep `M98 P2000` for calls to numbered `O2000` subprograms.

`SELECT` chooses the active device for the thread. A device may also be addressed explicitly at the start of a line:

```gcode
robot0 G01 X100 Y20 Z-80 F500
conveyor0 M311 S100
encoder0 M317
device0 M42 P1
```

Valid device names are `robotN`, `conveyorN`, `encoderN`, `sliderN`, and `deviceN`. Explicit device addressing is recommended in production programs.

### Editor assistance

- Autocomplete opens after entering a keyword or variable; press `Ctrl+Space` explicitly. Suggestions include control flow, G/M codes, primitives, devices, and variables in the active project.
- The editor shows the command signature and active argument for both direct calls and `M98 P...(...)`.
- **Details** shows or hides the Problems, Watch, Threads, and Console pane. It is closed initially to leave more room for source code; validation errors open Problems automatically. Software cell faults remain visible outside this pane.
- **Problems** lists diagnostics; double-click an entry to navigate to the source line.
- **Watch** automatically follows `#...` variables referenced by source. Use **Pin variable** for telemetry or I/O not present in source. Values come from the current project's `VariableManager` namespace.
- **Threads** displays state, line, device, and detail for every G-Script thread. Double-click a row to switch editors.
- **Console** contains the device log, command input, and destination selector. Submitting a command can operate hardware; opening the tab alone does not.
- **New from template** creates a vision worker or robot pick worker. Generated code still requires real mapping, zone, pose, and machine-limit review.

`Validate`, autocomplete, Watch, and the template wizard never send hardware commands.

## 3. Generic commands and responses

```gcode
M98 Psend(deviceId, command, responseVariable, timeoutMs)
```

The first two arguments are required. `responseVariable` and `timeoutMs` are optional.

```gcode
M98 Psend(encoder0, "M317", #EncoderReply, 1000)
; Psend faults on a timeout or device error; EncoderReply contains the response.

#SafeZ = -200
#PickZ = -300
M98 Passert(#SafeZ > #PickZ, "Safe Z must be above Pick Z")

#IoCommand = "M42 P1"
M98 Psend(device0, #IoCommand, #IoReply, 1500)
```

While waiting, the thread is in `WaitingForDevice`. A device error or timeout transitions it to `Faulted`; execution does not continue automatically.

Each physical device processes only one response-bearing command at a time. G-Script also holds a device lease while awaiting a response: a competing G-Script worker faults instead of interleaving commands. Assign one worker to each actuator. `DeviceCommandBroker` queues commands from multiple G-Script threads in FIFO order and routes each response to the owning request. Manual and remote motion commands are blocked in AUTO. Safety stop commands have priority and may cancel queued work. Do not bypass the broker with another G-code path.

### Closed-loop process waits

```gcode
M98 PwaitUntil(condition, timeoutMs[, pollMs[, message[, resultVariable]]])
```

`PwaitUntil` reevaluates a `VariableManager` expression without blocking the thread. Non-zero is success. `pollMs` defaults to 20 ms and must be 5-1000 ms; timeout must be 1-86400000 ms. Without a result variable, timeout faults the program with the supplied message. With a fifth `#resultVariable`, success writes 1 and timeout writes 0, then execution continues. Invalid expressions still fault. Confirm a pick from an actual vacuum sensor:

```gcode
M03
M98 PwaitUntil(#Vacuum.R0.OK == 1, 500, 10, "robot0: vacuum timeout")
M98 PcompleteObject(0, #Target.UID, #Owner)
```

The I/O backend or device plugin must publish `Vacuum.R0.OK` into the active project. Never call `PcompleteObject` before pickup is confirmed. During the wait, the runtime state is `WaitingForCondition`, the expression appears in `GScript.<thread>.ActiveCondition`, and Stop remains responsive.

## 4. Variables and namespaces

Use relative names in G-Script. The application adds the active project namespace:

```gcode
#Speed = 500
#PickX = #Target.X
#Message = "ready"
```

Important runtime namespaces include:

```text
GScript.thread0.State / Running / LastError / Response
GScript.thread0.ActiveDevice / ActiveCommand / CurrentLine
Cell.State / FaultReason / ActiveWorkerCount
Cell.LastRejectedCommand / LastRejectedOwner / LastRejectedReason
robot0.Connected / State / Position.X ... Position.V / LastResponse
Encoder.0.RawPosition / Position / Velocity / LastUpdateAt
Camera.Connected / State / Width / Height
ExternalVision.State / Connected / FramesSent / ResultsReceived / LastLatencyMs
Tracking.0.State / LastFault / ObjectCount
Tracking.0.PendingFrames / PendingEncoderReads
Tracking.0.EncoderAgeMs / VisionAgeMs / LastCommitLatencyMs
Tracking.0.FramesCaptured / FramesCommitted / FramesRejected / FramesExpired
Tracking.0.FrameQueueOverflows / EncoderQueueOverflows
Tracking.0.Publications / PublicationsSuppressed / LastPublishDurationUs
Objects.Count
Objects.0.UID / Type / Confidence / Label / ExternalId
Objects.0.X / Y / Z / W / L / A
Objects.0.State / Confirmed / IsClaimed / ClaimOwner
```

G-Script can read every value published by a backend into the active project's `VariableManager`. It cannot access UI widgets or internal Qt objects directly.

When workers share an initialized numeric counter, use `atomicAdd(#Cell.Count, 1)`. It reads and updates the counter in one operation and preserves its storage lifetime. A regular assignment such as `#Cell.Count = #Cell.Count + 1` evaluates the expression and writes separately. Use `PcompareExchange` for handoffs that should succeed only from an expected state.

## 5. Functions and local variables

Function arguments are local. Declare temporary values with `LOCAL`; they are removed when the function returns and never pollute the project store.

```gcode
FUNCTION Sum(limit)
    LOCAL #i = 0
    LOCAL #total = 0
    WHILE #i < #limit
        #total = #total + #i
        #i = #i + 1
    ENDWHILE
    RETURN #total
ENDFUNCTION

#Result = #Sum(10)
```

Assigning to a variable that was not declared `LOCAL` still creates or updates a project variable for backward compatibility.

## 6. Control flow

```gcode
IF #Value > 10
    #Class = 2
ELIF #Value > 5
    #Class = 1
ELSE
    #Class = 0
ENDIF

FOR #i = 0 TO 9 STEP 1
    IF #i == 5 THEN CONTINUE
ENDFOR

WHILE #Counter < 100
    #Counter = #Counter + 1
    IF #Counter > 20 THEN BREAK
ENDWHILE

SWITCH #Class
CASE 0
    #BinX = 100
CASE 1
    #BinX = 200
DEFAULT
    #BinX = 300
ENDSWITCH
```

`SWITCH` does not fall through. After one branch executes, control advances past `ENDSWITCH`. Place `LABEL/JUMP` at outer block boundaries; never jump between scopes inside `IF`, `FOR`, `WHILE`, `SWITCH`, or `FUNCTION`.

## 7. Multi-robot vision and tracking

Vision thread:

```gcode
LABEL VISION_LOOP
M98 PcaptureAndDetect(0)
M98 Pdelay(10)
JUMP VISION_LOOP
```

Robot worker:

```gcode
SELECT robot0
#Owner = "robot0"

LABEL WORK_LOOP
M98 PclaimObject(0, #Target, #Owner, -180, 180, 300, 450, -1, 30000)

IF #Target.Found == 1
    IF #Target.Confidence >= 0.60
        G01 X[#Target.X] Y[#Target.Y] Z-80 W[#Target.A] F500
        ; Perform the pickup cycle.
        M98 PcompleteObject(0, #Target.UID, #Owner)
    ELSE
        M98 PreleaseObject(0, #Target.UID, #Owner)
    ENDIF
ELSE
    M98 Pdelay(20)
ENDIF
JUMP WORK_LOOP
```

A claim snapshot contains `Found`, `UID`, `Type`, `Confidence`, `Label`, `ExternalId`, pose, dimensions, owner, state, and frame ID. Release an abandoned pre-pick claim with:

```gcode
M98 PreleaseObject(0, #Target.UID, #Owner)
```

Never write `IsPicked` directly because that bypasses multi-robot ownership.

## 8. Runtime state and fault handling

Runtime states are `Idle`, `Validating`, `Running`, `WaitingForDevice`, `WaitingForTimer`, `WaitingForCondition`, `Completed`, `Faulted`, and `Stopping`.

Resolve all **Problems** errors before running. On a fault, inspect:

```gcode
#LastState = #GScript.thread0.State
#LastError = #GScript.thread0.LastError
```

Use `Passert` to stop when a process condition is invalid. Do not use fixed delays to guess that a camera or device has finished; use `PcaptureAndDetect`, `Psend`, and `PwaitUntil` for actual acknowledgements or state.

### Cell state and controlled stop

The G-Script status bar reports `CELL: READY`, `AUTO RUNNING`, `PAUSED`, `FAULTED`, or `RECOVERING`:

- Starting the first G-Script places the cell in `AutoRunning`; `Cell.ActiveWorkerCount` tracks all workers.
- A worker fault or pause triggers controlled stop: stop camera cycling, cancel queues, send stop commands to registered robots/conveyors/sliders, and request all running G-Scripts to stop.
- A device command timeout cancels that device's queued commands and faults the cell. It never sends the next command because a late response could be misidentified.
- In `Faulted`, only safety commands are accepted. **Reset fault** is enabled only after all workers stop and always requires operator confirmation.
- Reset clears only the software fault. Before confirmation, inspect E-stop/STO, robot workspaces, held parts, vacuum, and controller state. The old program never resumes automatically.

Terminal and custom conveyor commands must name their target, for example `conveyor0 M311 100`. Manual motion is rejected while the cell is in AUTO; stop commands such as `robot0 M84` retain safety priority.

### Network defaults

The control server binds only to `127.0.0.1` by default. DXV1 external detection remains available on that endpoint, while legacy assignments that run G-Script, edit source, emit events, or write variables are disabled. Enable LAN access only on an assessed trusted network. The legacy protocol has no TLS or token and must never be exposed to the Internet. `Network.AllowLegacyRemoteControl = true` is only a compatibility switch for an explicitly reviewed deployment.

## 9. Tracking realtime settings

In **Tracking Runtime Configuration**, select `trackingN`, configure the encoder,
tracked-object list, direction-vector variable, and real-time limits, then click
**Apply Tracking Settings**:

- `Publish period`: snapshot period for the UI and `VariableManager`; default 50 ms. Use zero only when every encoder sample must publish.
- `Maximum camera age` and `Maximum encoder age`: maximum input age before health becomes stale.
- `Frame completion timeout`: maximum time for one frame to receive capture/detect encoder samples and detections.
- `Maximum queued frames` and `Maximum queued encoder samples`: backlog limits. New work is rejected with an overflow counter when full.

The UI's **Tracking status** line shows health, input age, queue depth, commit latency, and last fault. Persistent settings use `trackingN.Realtime.*`; session telemetry uses `Tracking.N.*`.

Tracking uses separate internal and publication rates. Every encoder sample updates the pose used for claims, so reducing UI publication frequency never makes claim coordinates stale.

## 10. Safe commissioning sequence

1. Validate the program and resolve every error.
2. Run vision only; verify coordinates, UIDs, confidence, and encoder values.
3. Dry-run the robot at Safe Z with the end effector and conveyor disabled.
4. Run one robot with the conveyor at low speed.
5. Verify release and complete behavior when stopping mid-cycle.
6. Enable additional workers and increase speed incrementally.

G-Script does not replace E-stop, STO, mechanical limits, or PLC safety.


## Object Detector: multiple cameras

Use **Object Detector → Inspect → Copy G-Script** to copy a read loop containing
the selected camera's stable ID. Paste it into a Program G-Script thread. Configure
a source and enable at least one detector first. The sample starts that camera and
waits for newly captured, processed frames; it contains no robot commands.
Camera names can change; commands address IDs. Each project has its own bridge.
Autocomplete, signature help and preflight argument checks support these commands.

| Command | Result |
| --- | --- |
| `M98 PvisionStart(cameraId)` | Start this camera if stopped. Returns after the start request; use Wait for readiness. Does not resume Review. |
| `M98 PvisionStop(cameraId)` | Stop this camera and invalidate its active claims. Affects all threads using this camera. |
| `M98 PvisionWait(cameraId, #Vision, timeoutMs)` | Wait for a processed frame captured after the request. Timeout is 1–120000 ms; timeout, removal, Review, processing error or configuration change faults the program. |
| `M98 PvisionRead(cameraId, #Vision)` | Read the latest available snapshot immediately. Check `#Vision.Ready`. |
| `M98 PvisionObject(cameraId, index, #Object)` | Read detection index 0–299 from this script run's last Read/Wait snapshot for the camera. Check `.Found`; this does not reserve the object. |
| `M98 PvisionClaim(cameraId, #Pick[, algorithm[, classId[, leaseMs]]])` | Reserve one eligible tracked object. Defaults: `Blob`, any class (`-1`), 5000 ms. Algorithms: `Blob`, `Circle`, `Template`, `YOLO`, `QR`, `External`. Lease range: 100–30000 ms. |
| `M98 PvisionRelease(cameraId, #Pick.Token)` | Explicitly return an unprocessed claim so another worker can receive it. |
| `M98 PvisionComplete(cameraId, #Pick.Token)` | Acknowledge successful processing; this tracked ID cannot be claimed again while it remains in the tracker. |

Camera IDs and algorithm names may be quoted literals or string variables. Result
arguments are variable prefixes, such as `#Vision0` or `#Worker1.Pick`. Results are
runtime variables in the project; use a distinct prefix per concurrent worker.

Read/Wait results include `.Ready`, `.CameraId`, `.FrameId`, `.Revision`, `.AgeMs`,
`.Count`, `.Pass`, `.Verdict`, `.State`, `.Reason`, `.CoordinateTarget`, plus
`.CountReady`, `.CountEpoch`, `.Crossed`, `.Forward`, `.Reverse`. `Count` is the
number of detections, which may include overlapping outputs from different
algorithms. `Pass` is 1 only for an enabled inspection whose verdict is OK.
Compare counting totals only within the same `CountEpoch` and while `CountReady=1`.

Object/Claim add `.Found`, `.UID`, `.Label`, `.Algorithm`, `.Type` (class ID),
`.Confidence`, `.PixelX`, `.PixelY`, `.WidthPx`, `.HeightPx`, `.WorldValid`, `.X`,
`.Y`, `.AreaPx`, `.PixelAngle`, `.PixelAngleValid`, `.Angle`, `.AngleValid`,
`.AngleAxial`, `.Code`, `.CodeValid`; Claim also provides `.Token`.
Angle is in the mapped frame in degrees, and is valid only after mapping. Blob
long axes have 180° ambiguity and square/round blobs are invalid; QR angles refer
to the directed label edge. Angle never means a W/U/V joint command. Enable Angle
and use measured joint calibration for orientation workflows. QR Code is the UTF-8
payload belonging to this UID. Numeric comma payloads such as `"12,34"` remain
strings through detector replies and direct variable assignments. Explicit quoted
strings retain string type; `(12,34)` still creates a point.

Pixel values refer to the processed image
(after geometry/ROI). X/Y are mapped mm only when WorldValid=1. CoordinateTarget
is the mapping label, not automatic selection of a robot. Object lookup holds a
consistent Read/Wait snapshot even if the next camera frame has already arrived.

Only Live results from the current configuration, without errors and no older
than 1000 ms, are valid. Read returns Ready=0 for stopped, Review, stale or invalid
results. Object lookup also expires after 1000 ms. Every result prefix is cleared
before a request, so timeouts cannot reuse a previous Found flag or coordinate.
Wait observes the next fresh frame of a running source; it is not a hardware
camera trigger or encoder-synchronized capture.

Claim additionally requires Track objects, a confirmed track observed in the
current frame and valid image-to-mm mapping. Each script run can hold one claim
per camera. Claims are serialized across workers; tokens belong to the requesting
run. Finish the physical operation before Complete. Use Release only if no
operation was performed. Stop/fault/finish of a script, expiry, Review, camera stop,
configuration changes and detector errors invalidate outstanding tokens and block
reclaiming those IDs until they leave the tracker. Expiry does not automatically
return an object that may already have been picked. A new track ID is a new
candidate; physical re-identification across cameras or after tracking loss is
not provided. Choose one detection algorithm per physical pick workflow to avoid
duplicate candidates from overlapping algorithms.

For complete pick & place programs, use **Program → New from template → Object
Detector — tray/conveyor pick & place**. The new `PvisionPick`, `PvisionRefresh`
and `PvisionConveyor` commands add robot-frame zone checks and optional encoder
compensation; see [setup and limits](object-detector-pick-place.md).
Read/Object X/Y remain observed snapshot coordinates. Existing conveyor
programs using `PcaptureAndDetect`, `PclaimObject`, `PupdateTracking` and encoder
tracking keep their existing pipeline. Do not mix their UIDs with Vision tokens.

A runnable command tour with no robot/I/O commands is
[`15-object-detector.gcode`](../script-example/gscript-command-tour/15-object-detector.gcode).
It starts/stops the configured camera and demonstrates acknowledgements without
performing a physical pick. Change its camera ID before use.

## Structured cycle milestones

`M98 PcycleEvent(phase, cycle, uid, robot, evidence)` emits an application journal
record without device commands. Phase: `acquired`, `gripped`, `placed`, `verified`,
`rejected`. Cycle: integer 0–1000000000. Robot: `robot0`–`robot31`. Evidence:
`sensor`, `timed`, `dry-run`, `vision`. UID is an opaque string of at most 128
characters. Each record also identifies the worker/run and source SHA-256.

Generated pick/place recipes emit gripped/placed after their configured checks.
Timed evidence is a delay, not a sensor confirmation. Dry-run evidence certifies
no physical movement. Custom programs should emit only after their own checks.
These records do not restore physical state or make restart a transaction resume.

## Optional robot axis limits

The device broker applies enabled cell-scoped `robotN.MotionLimits` to all command
origins, including manual streaming and plugins. Each explicit axis word in an
absolute G0/G1 is checked inclusively against configured bounds. Non-finite, duplicate,
malformed, transformed and multi-line motion requests are rejected before dispatch.
Robot axes must match the configured count (3–6); W/U/V are individual joint angles.
A successful, awaited G90 acknowledgement is required before axis movement.
Homing, disconnect, coordinate-mode changes, timeout, cancellation and a controlled
stop clear that acknowledgement. Queued commands are checked again at dispatch.
Profile changes require Ready, no pending command and no mouse reservation.

Endpoint word checks do not establish Cartesian reachability or collision-free paths.
They do not inspect unmentioned axes or infer an initial position. Homing remains a
firmware operation; relative moves, arcs, velocity jogging and driver SYNC are rejected
when the guard is enabled. Profiles persist in cell packages; runtime coordinate-mode
confirmation does not. Use Robot → Limits to apply a profile; editing its saved variable
is a next-launch configuration change. Existing installations keep limits disabled until
the integrator enters measured bounds. Stop commands remain available.

A malformed saved profile blocks that robot even after acknowledging the cell fault;
apply a valid profile before motion. Native device aliases such as `robot00` resolve
to the same robot, limits and command reservation as `robot0`. Safety origin accepts
only recognized stop commands and cannot dispatch ordinary motion.

## Checkpoints and shared resources

`M98 Pcheckpoint(phase, cycle, uid, robot, tool, evidence)` synchronously commits a
checksummed, bounded recovery file using atomic replacement before continuing the
script. Phases follow `approaching → gripping → gripped → placing → released → placed`,
with a failed grip retry allowed back to `approaching`. Process paths use
`processing → completed`. Robot IDs are 0–31, tool IDs 0–31, cycle integers 0–1e9,
and evidence is `sensor`, `timed`, `vision`, `controller` or `dry-run`. Controller
evidence is only valid for process-path stages; it records command completion, not
inspection of the finished part. Dry-run does not persist a
physical operation. A checkpoint requires the cell recovery service. Each active run
has its own UUID/source SHA-256, and each robot/tool retains its own object state.

All G-Script actuator requests additionally commit intent before the device signal.
A failed write faults the run before dispatching that command. Read-only queries and
G90 do not open a physical transaction. A normally completed legacy script without
explicit tool checkpoints has no tracked held-object guarantee; interrupted actuator
requests still require reconciliation. Storage records command digest/opcode/device,
not a replayable command list. A cell lock prevents two processes opening its recovery
store concurrently. Unix commits synchronize the file and containing directory.
Actual controller/power-loss behavior still requires hardware acceptance.

`M98 PresourceLock(name, timeoutMs)` acquires an exclusive named resource; a busy
resource is polled without blocking the script event loop, with a 10–120000 ms deadline.
Names match `[a-z][a-z0-9_.-]{0,63}`. `M98 PresourceUnlock(name)` requires ownership.
Acquire multiple resources in alphabetical order. Each run may own up to 32 resources.
They persist on fault/restart and are cleared only by physical reconciliation; no
expired timer can release a region while a robot may still occupy it. Every cooperating
worker must acquire the same name before using a common station. This is a program
coordination contract, not cross-camera object fusion or geometric collision checking.

Recovery files are local to the physical cell namespace and never included in a
`.dxcell` configuration import. Operate > Recovery validates the reviewed revision,
all outcomes and operator notes, and rejects reconciliation while workers/commands
are active. Manual recovery allows manual commands with AUTO/remote/plugin/tracking
commands blocked. No automatic reconnect, tool release or instruction-stack resume
is performed. Production totals separate sensor/timed evidence; rolling outcome
history retains up to 128 records within its byte budget; older outcomes are removed
before active checkpoints or totals. The journal retains its existing rotated events,
including a separate object record for each recovery decision.


### Shared conveyor frames and queue

`visionRobotFrame(camera, robot, tx, ty, tz, r00, r01, r02, r10, r11, r12, r20, r21, r22)` binds a measured rigid conveyor-to-robot transform to the script run. Rotation is row-major; positions are mm. W/U/V remain joint commands.

After `visionStart` and `visionConveyor`, use `visionQueue(camera, maxTravelMm, maxAgeMs, identityToleranceMm)`. Camera mapping must target `conveyorN`, where N is the tracking ID, with its contact plane at Z=0. Every worker must use identical queue/encoder settings. `visionPick` supports an optional eleventh argument, `leadMs` (0–30000), after leaseMs; predicted position at the end of that interval must remain inside the robot's pick bounds. `visionRefresh` checks the current position using the immutable claim anchor and frozen robot frame.

Results include QueueCount and QueueFault. The queue keeps offscreen identities while camera and encoder remain live. It is bounded and does not persist across restarts. After a fault, stop workers, reconcile held parts and clear the whole belt before `visionQueueReset(camera)`. Reset requires a live empty image and no other encoder-bound workers/claims; it cannot inspect the offscreen belt. Bind the frame and queue again afterwards. See `script-example/gscript-command-tour/21-shared-conveyor.gcode`.

## Source-qualified object API

Use `objectClaim`, `objectRelease` and `objectComplete` with an explicit
`camera:<id>` or `tracking:<id>` and a result prefix. The runtime checks source
and per-run ownership before acting; a camera token cannot be used as a legacy
tracking UID. See [the unified API examples and compatibility boundary](codebase-strengthening.md#one-script-api-for-object-ownership).

## Encoder-derived output pockets

These commands use a cell-scoped ledger for fixed-pitch, mechanically registered, populated output fixtures. They are independent of camera IDs. Geometry is in an output conveyor frame with contact plane Z=0.

```gcode
M98 PpocketSetup(name, trackingId, pitchMm, commissioningDatumMm, x, y, z, dx, dy, dz, trackedTravelMm, maximumSpeedMmS)
M98 PpocketFrame(name, robot, tx, ty, tz, r00, r01, r02, r10, r11, r12, r20, r21, r22)
M98 PpocketClaim(name, result, robot, minX, maxX, minY, maxY, claimToReleaseMs, leaseMs)
M98 PpocketRefresh(name, token, result)
M98 PpocketComplete(name, token)
M98 PpocketRelease(name, token)
M98 PpocketStatus(name, result)
M98 PpocketClear(name)
M98 PpocketArm(name)
```

Setup never arms or resets a ledger. Stop every worker, physically reconcile/clear the boxes and align an empty reference box at its taught physical datum before Clear/Setup/Arm. Arm requires fresh encoder samples and at least 100 ms of measured standstill; the current reading becomes the runtime reference, without resetting incremental counts. Physical alignment and box presence are operator/mechanical responsibilities. No phase, pending claims or occupancy is restored after application restart.

Reservations are atomic on the GUI-thread bridge, owner/token bound and bounded by the configured window (up to 4,096 candidate pockets). Release is valid only before physical placement begins; complete checks fresh phase/pose after confirmed tool release. Expired/abandoned pockets become uncertain and cannot be reused in that phase. A stale encoder (>150 ms), inter-sample gap (>250 ms), reverse travel or speed above the configured limit invalidates phase. A second planner cannot bind the same output tracking encoder; there are at most 32 planners per cell. Run IDs use a fresh PocketEpoch; pocket ordinals can repeat in a different phase.

Status provides Ready, Reason, Placed, Reserved, Missed, Uncertain, EncoderPosition and ReferenceEncoder. Claims/refresh additionally return Token, UID, XYZ, VelocityXYZ, PlaneValid, NormalXYZ and CoordinateTarget. The bridge journals pocket lifecycle events with epoch, owner, token, ordinal and encoder reading.

`visionPick` also accepts optional argument 12, anglePolicy: 0 = unrestricted, 1 = valid calibrated angle, 2 = valid directed angle. Invalid angles are filtered before claiming. A shared robot frame retains ConveyorAngle, ConveyorAngleValid and ConveyorAngleAxial while clearing robot AngleValid: conveyor angles remain measurements, not joint commands. Automation Setup uses the per-robot angle calibration to generate W commands.

See `script-example/gscript-command-tour/23-encoder-pockets.gcode` and [the operator guide](spoon-two-belts-operator-guide.md).
