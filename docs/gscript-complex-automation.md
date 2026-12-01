# Complex G-Script automation

The 2026-10-06 review covered runtime, Validate, editor, CLI, device coordination, shared variables and Object Detector integration. G-Script orchestrates devices; software tests alone cannot establish every physical automation capability.

| Workflow | Implementation | Conditions / limits |
|---|---|---|
| Sequential stages, recipes, sorting, reject | FUNCTION, LOCAL, RETURN, IF, SWITCH, FOR, WHILE | 64 call levels; no nested function declarations |
| Bounded sensor retries | `PwaitUntil(..., #result)` inside FOR; result 1/0 | Expression/device faults still stop |
| Worker coordination | Project variables + `PcompareExchange` | Initialize before workers; separate result variable per worker |
| Multiple robots/devices | One worker per mechanism; command acknowledgements | One concurrent motion owner per robot |
| Stationary pick & place | visionWait → visionPick → visionRefresh → grip confirmation → visionComplete | Correct robot mapping, bounds and heights |
| Moving pick & place | visionConveyor + encoder + refresh + SYNC | Fresh encoder, active lease, reachable speed/bounds |
| Multiple-camera inspection/tracking | Per-camera IDs, snapshots, UID/token | No cross-camera identity fusion |
| Stop during logic-only loops | Yield after at most 128 instructions or about 5 ms | Not physical stop latency; slow synchronous plugins can block |
| UI, CLI and plugins | Shared Validate, workers and CellSupervisor | Cell faults require explicit inspection/reset |
| Restart recovery | Durable checkpoints + Operate → Recovery | Reconcile objects/tools/resources, then restart at entry; no restored stack or multi-device transaction replay |
| Real-time motion and safety | Dedicated firmware, PLC and safety circuit | G-Script loops are not real-time controllers |

## Hardware-free example

Open `script-example/gscript-command-tour/17-automation-state-machine.gcode` in Program. It simulates part waiting, at most three retries, function results and station states. Runtime/CLI integration tests execute it.

Pick templates are in `script-example/object-detector-pick-place/`; see [pick & place](object-detector-pick-place.md). They default to DryRun and require machine configuration before motion.

## Branch on timeout

```gcode
M98 PwaitUntil(#Sensor.PartReady == 1, 1000, 20, "Part missing", #Station.Ready)
IF #Station.Ready == 1
    M98 PlogMessage("Part ready")
ELSE
    M98 PlogMessage("Retry or reject this cycle")
ENDIF
```

The fifth argument is optional. Without it, timeout faults the worker. With it, the result starts at 0, becomes 1 on success and remains 0 on timeout; execution continues. LOCAL results work. The condition is reevaluated on each poll, including `[...]`.

Bound retries with FOR. Do not automatically replay motion after a lost ACK: physical completion is unknown. Device, vision and calculation errors still stop.

## Atomic state changes

```gcode
; Coordinator initializes #Cell.Station = 0 before workers start.
; Each worker uses its own result name, or a FUNCTION-local result.
M98 PcompareExchange(#Cell.Station, 0, 1, #R0.Claimed)
IF #R0.Claimed == 1
    M98 PlogMessage("This worker accepted the task")
ENDIF
```

Comparison/update occurs under one lock; only one contender gets 1 for a shared 0 → 1 transition. An uninitialized variable returns 0. The shared variable must be project-scoped, not LOCAL; result and shared names must differ. Successful transitions are runtime state, not restart checkpoints.

This is atomic for **one variable**, without multi-variable transactions or robot locks. Use one payload writer, publish READY afterward, and read only after accepting READY. A receiver acknowledges DONE before reuse. If a worker stops mid-handoff, recovery must reconcile physical state.

## Control-flow rules

- FUNCTION isolates LOCAL and IF/FOR/WHILE/SWITCH state; early RETURN restores caller blocks.
- BREAK/CONTINUE exits nested branches within its loop.
- JUMP/GOTO stays in a block or exits to an enclosing block; it cannot enter a block midway or cross FUNCTION boundaries.
- FOR accepts start/end/step expressions. STEP 0 and nonfinite values are errors.
- Inline IF/ELIF/ELSE does not skip the following instruction.
- Quoted strings preserve spaces, operators, `;` and `[...]`. Quote escaping is unavailable; use the other quote type where needed.
- Division/modulo by zero, invalid numeric operands and nonfinite coordinates fault before motion. AND/OR short-circuit.

## Checkpoints and shared resources

Generated programs checkpoint command intent and grip/place outcomes per tool. Faults or reopened interrupted cells require **Operate → Recovery** to reconcile parts, tools, trays and machines before a fresh run. Commands/stacks are not replayed. **Production** displays/export CSV/JSON outcomes.

Use `M98 PresourceLock("station", 5000)` before a shared station and `M98 PresourceUnlock("station")` afterward. Every worker must cooperate with the same names. Acquire multiple locks in alphabetical order; faults do not automatically release them. Locks coordinate programs without collision calculation or cross-camera UID fusion.

## Machine-specific requirements

Calibrated shared-conveyor operations now retain upstream parts outside the camera; see [shared calibration](automation-calibration.md#one-camera-multiple-robots-one-conveyor). Cross-camera fusion, mid-motion stack resume, hardware exposure/encoder synchronization and controller-specific plugin capabilities still require explicit device/state contracts and cell acceptance.

Tests use mock responses, synthetic frames/encoders or unopened adapters. They do not certify physical pickup accuracy, mechanical Stop latency or hardware recovery.
