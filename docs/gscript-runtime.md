# G-Script Runtime Operator Guide

In **Program → More → G-Script reference**, start with the
[first program](programming-start.md), search a command, or select this runtime guide.
For firmware commands, use the [G-code reference by device](programming-gcode.md).

For executable examples of the built-in commands, start with the
[G-Script command tour](gscript-command-tour.md). It separates software-only
examples, isolated hardware-contract tests, and read-only robot queries.

Use the [G-Script acceptance checklist](gscript-acceptance-checklist.md) to
separate software verification from physical commissioning and verify that
production integrations use the correlated tracking adapters.

Commissioning-ready examples are in `script-example/multi-robot-sorting/` in both the source tree and release package. Open `00-vision-tracking`, `10-robot0-type0`, and `11-robot1-type1` in three separate G-Script threads.

## 1. Scope

The desktop companion `delta-x-cli` uses the same G-Script worker and connected
devices as Code Run. With Delta X Software open, use
`delta-x-cli run program.gcode --project project0 --thread 0`. It waits for the
result and supports Ctrl+C, `status`, `stop RUN_ID`, `--timeout` and `--json`.
See [Command-line G-Script execution](cli.md) for the complete guide.

G-Script orchestrates robots, conveyors, encoders, cameras, tracking, and I/O devices. Robot firmware remains responsible for motion interpolation. PLC, STO, E-stop, and safety circuits must operate independently of G-Script.

The application analyzes every program before execution. Structural errors, invalid canonical primitive arguments, unresolved control flow, unknown `M98` macros, and malformed device names block execution. They never fall through to the generic G-code path or reach a default robot.

## 2. Minimal program

**Hardware example:** the following program homes and moves a robot. For a first
run without a device, use the [software-only exercise](programming-start.md).

```gcode
SELECT robot0
G28
G01 X0 Y0 Z-100 F500
delay(200)
```

`SELECT` chooses the active device for the thread. A device may also be addressed explicitly at the start of a line:

```gcode
robot0 G01 X100 Y20 Z-80 F500
conveyor0 M311 100
encoder0 M317
device0 M42 P1
```

Valid device names are `robotN`, `conveyorN`, `encoderN`, `sliderN`, and `deviceN`. Explicit device addressing is recommended in production programs.

### X Conveyor

In **Device**, select **X Conveyor**, check **Auto**, and click **Connect** to scan at 115200 baud. The app checks for `YesXConveyor` and prioritizes the conveyor's last-used port. Use **Cancel Scan** to stop scanning. For manual connection, uncheck **Auto** and click **Connect**, then choose **Serial** or **Socket**. The serial list shows the last device connected to each port. For Ethernet, enter the controller's configured IP address and port. On connection, the app reads the current mode. Use **Apply Mode** to change it.

- In **Velocity Control** (`M310 2`), **Run at Speed** applies a signed speed in mm/s with `M311`. Hold **Forward** or **Backward** to jog. **Stop** sends `M311 0`.
- In **Position Control** (`M310 1`), set a positive move speed with `M313`, then enter an absolute target in mm with `M312`. The controller acknowledges the move when it finishes. After stopping an active move with `M315 P`, click **Reset Position Origin**. The current motor position becomes 0 mm and the target field clears. Enter a new target to move again.
- In **Input Control** mode (`M310 3`), the controller's input pins (`M332`) and the encoder buttons (`M316 3`) drive the belt. A Desktop Conveyor calls this mode **Potentiometer**, because its onboard knob drives the belt. **Output Control** (`M310 0`) exposes the PUL, DIR, and EN motor pins.
- To use the built-in encoder, choose **X Encoder**, enable **Link to X Conveyor**, and select the conveyor. The X Conveyor and X Encoder are one controller board, so one connection serves both: **Connect** on either page opens the conveyor's connection, and the encoder page then shows `Via conveyorN`. Use absolute encoder reporting (`M316 0`) for tracking. The app reads `P0` with `M317` and resets the encoder with `M317 R`. The motor origin and encoder origin are separate.

[X Conveyor / X Encoder firmware command reference](https://docs.deltaxrobot.com/reference/gcodes/gc_industrial_conveyor/)

### Call by name

Write `delay(200)`, `logMessage("Ready")`, or `captureCamera()` directly. Parentheses are required even when there are no arguments. The same syntax calls a user-defined `FUNCTION`, a plugin primitive, or a named legacy subprogram (for example, `PickPart()` calls `OPickPart`). To pass parameters to your own routine, declare it with `FUNCTION`.

`M98 Pdelay(200)` and other legacy spellings still work. Keep using `M98 P2000` for a numbered subprogram such as `O2000`.

### Editor assistance

- Use **New**, **Open**, and **Save** on the editor toolbar. **New** creates a blank program and asks before replacing unsaved work. **Files** opens the optional browser; click a file once to open it. Switch to an idle worker before loading another program while one is running. Each worker keeps its own unsaved draft while the project is open.
- When closing a project or quitting, the app lists unsaved programs across the affected workers. **Save All** asks for a path for unnamed programs; canceling a file picker or encountering a save error keeps the window open. Files saved before a later failure stay saved. **Discard** closes without saving the listed drafts, and **Cancel** keeps them open. If two drafts use the same file, use **Save as…** to separate them before closing.
- Select the **Default robot** before pressing **Run**. Explicit device IDs in source are unchanged. **Stop** affects the selected worker; **Workers** shows other running workers. The syntax indicator does not describe hardware readiness.
- **More → Run current line** runs only the line at the cursor after confirmation. Clicking source text never runs it.
- **Find** (`Ctrl+F`) searches the current program. Use line numbers in the editor to match diagnostics and runtime messages.
- **Format code** renumbers the statements `N0`, `N5`, `N10`… and updates every `GOTO` to the new number of its statement. It removes indentation and repeated spaces and keeps at most one blank line in a row. Comments, `%`, `LABEL`, `O…` and block lines (`IF`, `ELSE`, `FOR`, `WHILE`, `FUNCTION`, `RETURN` and their `END…` lines) get no number. A number written on one of those lines moves to the next statement, so do not make a `GOTO` point at a block line. Programs over 4000 lines are not formatted.
- Click a number to open the dial beside the script. Turning the outer ring adjusts it by 1. Turning the inner ring adjusts it by 0.1. To type a value, press **Enter** when finished. While the worker is idle, editing a literal updates the script text.
- While a program runs, you can tune its numbers with the dial. Click a coordinate (`X`, `Y`, `Z`, `W`, `U`, `V`) or a feed (`F`) in a `G0`–`G3` robot move. A coordinate must be a plain number; a feed can also be a direct variable such as `F[#BeltTune.Speed]`. X Conveyor `M311` and `M313` speed arguments work the same way. **Next cycle** marks a queued change.
  - A speed takes effect at the next iteration of the outer loop, or at the next backward jump that starts a cycle.
  - A coordinate takes effect only when a whole pass of the loop that runs it is about to start. This keeps one pass from mixing old and new positions, for example an approach at the old X and a descent at the new one. A move in a function or subprogram counts as part of the loop that calls it.
  - A coordinate can stay queued. This happens when the move also runs after the loop ends, when a polling loop waits between two moves, or when the program jumps into the middle of the loop. It also happens when one physical cycle is split across several passes through the same label, as in a state machine. In those programs, tune the value while the program is stopped.
  - Each worker keeps its tuned values private to its own run. A qualified feed variable changes the speed on the lines that use it directly. Its shared project value stays available to other workers.
  - When the run ends, the values that took effect are written back into the program as unsaved edits, so you can review them and save. A value that the device rejected is not written back. Runs started from the command line leave the source unchanged.
- Autocomplete opens after entering a keyword or variable; press `Ctrl+Space` explicitly. Suggestions include control flow, G/M codes, primitives, devices, and variables in the active project.
- At the start of a line, choose a `WHILE`, `IF`, or `FOR` block to insert its opening and closing lines. Fill in the header and press **Tab** to enter the body. Choose **Insert example** to insert the previewed code. In a condition, type `#` for variables or add a space after a variable to see comparison operators.
- Inside a primitive call such as `delay(...)` or `M98 Pdelay(...)`, the editor displays the signature and active argument.
- **Inspect** shows or hides Problems, Watch, Workers, and Console. When validation finds problems, the button shows their count, for example **Inspect (2)**, and opens on Problems. The editor keeps its full height until you open the pane. The run status and software cell state share one line below the editor; hover over a shortened message to read all of it.
- **Problems** lists diagnostics; double-click an entry to navigate to the source line.
- **Watch** automatically follows `#...` variables referenced by source. Use **Pin variable** for telemetry or I/O not present in source. Values come from the current project's `VariableManager` namespace.
- **Workers** displays the program, state, line, device, and detail for every G-Script worker. Double-click a row to switch editors.
- **Console** contains the device log, command input, and destination selector. Submitting a command can operate hardware; opening the tab alone does not.
- **New from template** creates a vision worker or robot pick worker. Generated code still requires real mapping, zone, pose, and machine-limit review.

**Validate syntax**, autocomplete, Watch, and the template wizard never send hardware commands.

The workshop file `01-fixed-pick-place.gcode` is configured for a **Delta X 2** at `robot0` with a physical lower limit of `Z = -345 mm`. **Run** homes once and then repeats the pick-and-place path without vacuum by default. Clear the full path first. Set `#Fixed.Cycles = 1` for a supervised one-cycle test or keep `0` to repeat continuously. During a run, set the shared variable `Fixed.StopAfterCycle` to `1` to finish the current cycle and stop at clearance without an in-flight stop. The default XY and Z feed limits are 200 and 100 mm/s. The demo checks for zero work offsets and does not command a move below `Z = -335 mm`. Use `#Fixed.RunRobot = 0` to preview without sending commands. Do not use this setup on another machine without reviewing its limits and fixture clearances.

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

While waiting, the thread is in `WaitingForDevice`. A motion or device fault stops the program. In a diagnostic script that has only sent read-only robot queries such as `Position` or `ROBOTMODEL`, a query timeout ends that program in `Failed` and leaves the cell available. The robot is checked and accepts commands again after a moment; press **Run** to retry. If it stays locked, use **Reconnect robot** in Program. A program that has already sent device actions still uses the cell fault path.

Each physical connection holds at most 64 waiting commands. A request that
exceeds this limit or expires while waiting is rejected before transmission.
Check the issuing worker or plugin for repeated requests if the queue fills.
Controlled stops retain priority.

Each physical device processes only one response-bearing command at a time. `DeviceCommandBroker` queues commands from multiple G-Script threads in FIFO order and routes each response to the owning request. Manual and remote motion commands are blocked in AUTO. Safety stop commands have priority and may cancel queued work. Do not bypass the broker with another G-code path.

Explicit numeric arguments must be finite and valid for their field. Durations
and timeouts are integer milliseconds: delay accepts 0-86400000; device and
condition timeouts accept 1-86400000. IDs are non-negative integers, type filters
accept -1 for any type, and claim leases accept 1-86400000 ms. The optional poll
period must be a positive integer and is then clamped to 5-1000 ms. Invalid
arguments fault the program before a request is sent; omitted optional arguments
still use their documented defaults.

### Closed-loop process waits

```gcode
M98 PwaitUntil(condition, timeoutMs[, pollMs[, message]])
```

`PwaitUntil` reevaluates a `VariableManager` expression without blocking the thread. Non-zero is success. `pollMs` defaults to 20 ms and is clamped to 5-1000 ms. Timeout faults the program with the supplied message. Confirm a pick from an actual vacuum sensor:

Square brackets group the condition without freezing it: both
`#Ready == 1` and `[#Ready == 1]` read the latest value on every poll.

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

Quoted text is literal. Spaces, operators, semicolons, and square brackets
inside single or double quotes are preserved, including quoted `Psend`
commands. For example, `#Message="part[42]; ready"` stores that exact text.

Arithmetic requires finite numeric operands. Division/modulo by zero, malformed
expressions, invalid math-function argument counts, and non-finite results fault
the run instead of substituting zero. `^` is right-associative exponentiation;
`AND` and `OR` short-circuit their right operand. String equality and inequality
remain supported. For compatibility, reading an undefined variable by itself
returns its name; using that value as a numeric operand or condition faults.
Initialize variables explicitly before using them in calculations.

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

In **Program**, click a stored numeric project variable to adjust it. The outer ring steps by 1 and the inner ring by 0.1. **Apply** updates the project value for the next variable read. If another writer changes the value first, use **Reload** to see the latest value.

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

Returning from a function also exits its active `IF`, `FOR`, `WHILE`, and
`SWITCH` blocks. Blocks belonging to the caller remain active, so an early
`RETURN` inside a function's loop does not change the caller's loop state.

Legacy `M98 P...` subprogram calls use the same block ownership rule: `M99`
discards the subprogram's active blocks and preserves the caller's blocks.
`BREAK` and `CONTINUE` cannot control a caller's loop across either a function
or legacy subprogram call. Legacy subprogram nesting remains limited to 20 calls.
An early `M99` may appear inside these blocks; the definition still ends with
its own top-level standalone `M99`. Main flow skips the complete definition,
including code after an early return. `M99` cannot return an outer subprogram
from inside a called function, and `RETURN` cannot return an outer function
from inside a called legacy subprogram.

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

A single-line `IF ... THEN statement` executes its statement once and then
continues at the next source line, unless that statement jumps or calls a
subprogram. Local-only loops yield periodically to process Stop requests and
incoming runtime updates; they do not require a delay command for responsiveness.

`BREAK` exits the nearest active `FOR` or `WHILE` in the current function;
`CONTINUE` advances that same loop. Both discard crossed `IF` and `SWITCH`
frames while preserving blocks surrounding the loop. A function cannot break
or continue a loop belonging to its caller. Numeric `FOR` bounds and steps may
be expressions, for example `FOR #i = 1 + 1 TO #Count * 2 STEP 1 + 1`; a zero
step or a counter that cannot advance within its numeric range faults.

## 7. Multi-robot vision and tracking

For stationary parts or a one-frame result without encoder input, see
[Detector Tools](detector-tools.md). `detect(profile, list)` publishes an
editable `VisionLists.<list>` and does not update tracking.

In **Vision**, use **Calibrate XY** and verify several points that
were not used for calibration. This maps image pixels to millimeters on the
calibrated plane, including the object's orientation and dimensions. Use the
surface of the part at the pick height as the calibration plane. Set the
robot's pick Z separately. A camera image without valid mapping cannot feed the
tracking list. For a shared conveyor, define zones in the calibrated conveyor
frame and transform each pick to its robot frame.

### Read, claim, edit, and remove

The configured tracked list is readable as `#Objects.Count`, `#Objects.0.UID`,
`#Objects.0.X`, `#Objects.0.Y` and other fields. Indices change as the list is
updated. Use the UID and claim owner for writes. Use a separate result name
per worker.

```gcode
objectsInArea(0, #Zone, -180, 180, 300, 450)
; #Zone.Status is READY when a current query is possible.
; #Zone.Count and #Zone.Found describe unclaimed, selectable parts.
; #Zone.0.UID, #Zone.0.X and #Zone.0.A describe the first result.
```

Add a final type argument to filter by object type. Use `claimObject` to
reserve a part atomically. A positive area count is an observation and can
change before the claim. To correct a claimed pose, use
`setObjectOffset(trackingId, uid, owner, dx, dy, dz[, dAngle])` in mm and degrees.
The correction replaces the previous offset for that UID, survives new frames,
and leaves the detector's association geometry in its original frame. Claim
again with the same owner and a window containing the corrected pose to
refresh the result.

After processing, `completeObject(trackingId, uid, owner)` leaves a visible
`PICKED` row and excludes it from future selections. `removeObject(trackingId,
uid, owner)` also removes the row from the published list. Both retain an
internal processed record as it travels through the tracking bounds. Release
an unprocessed claim with `releaseObject` if another worker should be able
to select it. Direct calls and the corresponding `M98 P...` forms are supported.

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

The application correlates tracking update, area query, claim, release, and completion
responses with a unique request ID. A late response from a stopped run cannot
advance a restarted worker or overwrite its claim-result variables. This
guarantee applies to the correlated application adapters; integrations using the
legacy uncorrelated signals should migrate to the correlated API. Stopping a
worker does not automatically release a physical pick claim: its lease expires
normally, or an explicitly reviewed recovery procedure releases it.

### Follow a velocity vector during a dwell

```gcode
SYNC robot0 (70, -40, 0)
syncDelay(robot0, 250)
```

`SYNC` sets signed X/Y/Z velocity components in the robot's frame, in mm/s.
An existing `QVector3D` G-Script variable is also accepted. `syncDelay` replaces a
stationary dwell with a straight move of `velocity × time`. Use a zero vector
for a stationary dwell. On Delta X 2, establish the homed pose before following.
The software uses the firmware time model to select a feed rate for the
requested duration and rejects the move when the model cannot match it.
When the Delta X 2 firmware acknowledges before the final interrupt, the
software holds that acknowledgement until the modeled end of the dwell.
The velocity ramps at the start and end, so verify allowable relative slip
with the part. The programmed feed rate is modal on the controller. Specify
`F` explicitly on the next move when it needs a different feed rate.

## 8. Runtime state and fault handling

Runtime states are `Idle`, `Validating`, `Running`, `WaitingForDevice`, `WaitingForTimer`, `WaitingForCondition`, `Completed`, `Failed`, `Faulted`, and `Stopping`.

Stopping or finishing a run clears its function and legacy subprogram return
stacks. A new run starts independently; `M99` without an active `M98` call faults
instead of returning into a previous program.

Runtime faults report the original source line and available device/command
and function/subprogram call context. The same data is available under
`GScript.<thread>.Failure.Line`, `.Source`, `.Device`, `.Command`, and
`.CallStack`, alongside `.LastError`. Starting a new validation/run clears the
previous failure context, including when the new source fails preflight.

Resolve all **Problems** errors before running. On a fault, inspect:

```gcode
#LastState = #GScript.thread0.State
#LastError = #GScript.thread0.LastError
```

Use `assert` or `M98 Passert` to stop the current worker with a line number and error message when a process condition is invalid. The worker enters **Program stopped** and releases its automation ownership. Do not use fixed delays to guess that a camera or device has finished; use `PcaptureAndDetect`, `Psend`, and `PwaitUntil` for actual acknowledgements or state.

### Cell state and controlled stop

The G-Script status bar reports `CELL: READY`, `AUTO RUNNING`, `PAUSED`, `FAULTED`, or `RECOVERING`:

- Starting the first G-Script places the cell in `AutoRunning`; `Cell.ActiveWorkerCount` tracks all workers.
- A worker fault or pause triggers controlled stop: stop camera cycling, cancel queues, send stop commands to registered robots/conveyors/sliders, and request all running G-Scripts to stop.
- A motion command timeout faults the cell and cancels queued work. On Delta X 2 and Delta X 3, a command that runs past its timeout is not failed at once: the software asks the robot for its state (`DeltaState`) and keeps waiting while the robot reports that it is still moving. The command times out only if the robot reports it is idle or does not answer.
- After a stop, a timeout or an interrupted query, a robot first refuses new commands while the software checks it, usually for under a second. The software discards late replies, asks `DeltaState`, and accepts new commands once the robot answers `Free` and no further reply arrives. No reconnect is needed. If the robot does not answer, reports `Stop` or `Pause`, or stays busy for 3 minutes, the robot stays locked and **Reconnect robot** or **Recover robot** appears. Conveyors and sliders still need a reconnect after a stop.
- **Stop** during a delay after a completed move ends the script and leaves the motors holding. If a move is still awaiting acknowledgement, the in-flight stop path applies.
- After all workers stop, **Recover robot** in **Device → Robot** or **Program**
  reconnects to the robot's saved port and checks for a valid position reply.
  The faulted cell permits this read-only check after a fresh connection.
  A failed check leaves the fault active and displays the reason for retry.
- Confirm the fault has been resolved and the cell is clear before recovery.
  If nothing needs a robot reconnect, **Reset fault** acknowledges the software
  fault. Recovery leaves Home, motor hold and program Run as separate actions.
  Delta X 2 firmware re-enables released motors through **Home**.

Terminal and custom conveyor commands must name their target, for example `conveyor0 M311 100`. Manual motion is rejected while the cell is in AUTO; stop commands such as `robot0 M84` retain safety priority.

### Network defaults

The control server binds only to `127.0.0.1` by default. DXV2 external detection remains available on that endpoint, while legacy assignments that run G-Script, edit source, emit events, or write variables are disabled. Enable LAN access only on an assessed trusted network. The legacy protocol has no TLS or token and must never be exposed to the Internet. `Network.AllowLegacyRemoteControl = true` is only a compatibility switch for an explicitly reviewed deployment.

## 9. Tracking realtime settings

In **Tracking Runtime Configuration**, select `trackingN`, configure the encoder,
tracked-object list, direction-vector variable, and real-time limits, then click
**Apply Tracking Settings**:

- `Publish period`: snapshot period for the UI and `VariableManager`; default 50 ms. Use zero only when every encoder sample must publish.
- `Maximum camera age` and `Maximum encoder age`: maximum input age before health becomes stale.
- `Frame completion timeout`: maximum time for one frame to receive capture/detect encoder samples and detections.
- `Maximum queued frames` and `Maximum queued encoder samples`: backlog limits. New work is rejected with an overflow counter when full.
- `Confirm frames`: consecutive observations required before a part can be selected. Default 2.
- `Duplicate radius`: reject an unmatched detection near the predicted position
  of an already processed part. Default 5 mm. Set it below the minimum spacing
  between parts or set it to **Off** to rely on ordinary association. Processed
  records expire when they leave the tracking bounds or the tracking list is reset.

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
