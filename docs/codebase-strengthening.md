# Codebase strengthening — 2026-10-08

This follow-up changes ownership and runtime boundaries, retaining project files,
firmware G-code and established plugin interfaces. It supersedes the architecture
and native-capture limitations of the earlier audit only where stated below.

## Cell control without widgets

`CellController` belongs to the QtCore-only `DeltaX::Control` library. It owns one
supervisor and broker per cell, program-start reservations, broker-state wiring,
timeout-to-fault transitions, owner cleanup and queued program stops. The desktop
registers workers and forwards immutable execution events; it displays cell state
and supplies device transport and persistence adapters.

Preparing a run reserves its worker before a confirmation dialog is shown. A
controlled stop invalidates that reservation even if the operator resets the
cell while the dialog is open. Commit and late worker events recheck admission.
Widget state cannot resurrect the old run. Domain-policy tests instantiate the
controller without GUI, script interpreter, transports, settings or OpenCV.

`RobotWindow` still composes UI and adapters and keeps compatibility pointers to
the services. This is a concrete extraction of control policy, not a claim that
all historical UI state has become private or that the facade has disappeared.

## Language core and runtime services

`GScriptExpression` evaluates precedence, associativity, comparisons, strings,
short circuiting and unary signs with an injected atom resolver. It uses only
QtCore and standard C++; it knows no workspace, device or interpreter object.
`GScriptMath` supplies finite, validated mathematical functions using degrees.
Expression length, nested groups and reentrant function lookup are bounded.
The nesting budget also covers binary expression chains. Typed Boolean result
fields resolve to numeric `1`/`0`, including function locals, so ownership tests
such as `#Pick.Found == 1` retain the established G-Script convention.

The runtime's atom resolver supplies variables and functions. Cloud calibration
and its scoped storage live in `GScriptCloudPointService`, outside the expression
engine. Invalid function arity is rejected before indexing arguments. Unused
legacy expression normalization, alternate calculation and math dispatch paths
have been removed; existing runtime tests characterize active semantics.

The interpreter still coordinates asynchronous automation commands. Replacing
its entire scheduler, or removing established firmware/plugin commands, is not
part of this extraction.

## One script API for object ownership

New programs can use the same command family for both providers:

```gcode
M98 PobjectClaim("camera:feeder", #Pick, Blob, -1, 5000)
; Move and verify the grip/placement using #Pick fields.
M98 PobjectComplete("camera:feeder", #Pick)

M98 PobjectClaim("tracking:0", #Pick, 0, 300, -100, 100, -1, 5000)
; Move and verify the grip/placement using #Pick fields.
M98 PobjectComplete("tracking:0", #Pick)
```

`objectRelease(source, #Pick)` abandons a claim. Results retain `Source` and
`SessionOwner`; release/complete reject a foreign source, previous execution or
missing claim. Camera tokens are never coerced to integer tracking UIDs. A
completion/release invalidates the local handle; backend acknowledgment remains
mandatory. Unified legacy claims are cancelled when their owning run finishes,
stops or faults.

The two detection/tracking implementations remain providers behind this adapter.
They are not physically deduplicated against one another: feed a given physical
object stream to one ownership provider. Raw compatibility APIs retain their
existing explicit-owner contracts. Conveyor refresh and shared robot transforms
remain available through `visionRefresh`, `visionPick` and the vision bridge.

## Native capture containment

USB/UVC, stream and video decoding now run in a child process selected through
`--camera-capture-helper` before desktop creation. Each camera has its own process;
only one request can be pending. Opens/reads have deadlines; a hung or crashed
capture process faults that source and is killed without terminating application
threads. Reopening is explicit; no motion is replayed. This applies to the
Object Detector, shared legacy camera and camera-selection probes.

The protocol limits JSON packets to 32 MiB and dimensions to 4096 × 4096. Frames
are lossless PNG and validated before decoding. Queues coalesce frames and apply
backpressure; no asynchronous frame flood is admitted. PNG encoding/IPC overhead
must be measured at the customer's actual camera resolution and line speed.

Process faults are exercised using actual child processes: hung open/read,
abnormal exit, malformed/oversized replies, recovery through a real video file
and bounded stop. Load regression drives eight camera workers through 32,000
frame offers with independent results and bounded shutdown. This short stress
regression is not a production-shift soak or a throughput promise.

Third-party legacy industrial plugins still run under their existing plugin
contract. Their widget/SDK initialization and destruction cannot be moved to this
OpenCV helper without a vendor-specific adapter. No real industrial SDK is
installed in this workspace; generic capture containment does not certify those
plugins. Algorithm/model execution remains on vision worker threads.

## Evidence and remaining acceptance

Generated reports are under `build/strengthening-*`. The final verification index
records the complete test run, any subsequent affected-suite reruns, core
sanitizers and desktop build. CI repeats capture fault/load cases on macOS,
Windows and Linux and can be dispatched manually.

Actual Windows/Linux execution, physical robot/camera/encoder accuracy,
industrial SDK/model acceptance and production-shift load remain pending. The
[customer-cell acceptance matrix](customer-cell-acceptance.md) defines their
required evidence. Automated simulator success cannot mark these items passed.
