# Source audit corrections — 2026-10-08

This change addresses F01–F06 from the source inventory and targeted review.
It does not certify that every line in the repository is free of defects.

| Finding | Correction | Regression |
| --- | --- | --- |
| F01: numeric Move discards zero and ignores E/J | Omitted fields use `Robot::Unchanged` (NaN); finite zero is transmitted. E/J use their arguments. XYZ-only moves retain the other joints; synchronized commands include W/U/V. Home/previous pose and belt motion state initialize deterministically. Numeric synchronized moves use the bounded 3-D intercept solver, preserve a stopped target, and reject unreachable interception without transmitting motion. | `movePreservesZeroAndOmittedJoints` |
| F02: switching/loading/removing a camera blocks the GUI | Legacy camera operations queue to acquisition; open results carry request IDs and deadlines. Phone pairing uses an owned, cancellable worker job with an 8 s deadline; destroying the dialog cancels queued work. Session thread handles outlive the editor and clean themselves after acquisition returns. Removal retains pending sessions for bounded cell-close preflight. No running QThread is destroyed or forcibly terminated. | `removingStalledCameraKeepsGuiResponsiveAndRetainsWorker`, `stalledCaptureVetoesDestructionWithoutFreezingGui`, `phonePairingCancelDoesNotWaitForBusyCamera` |
| F03: closed socket QObjects accumulate | Disconnect removes TCP state and schedules socket deletion on its owner thread. HTTP and Blockly use the same owned client lifecycle. Lambda connections carry a receiver context. | `closedSocketsAreReleasedAndSplitPostIsAtomic` |
| F04: partial HTTP POST executes prematurely | Shared incremental HTTP parser, 16 KiB headers, 1 MiB body, 10 s request deadline. Only the complete declared body reaches dispatch. Duplicate/invalid lengths, transfer encoding, extra payload and unsupported methods are rejected. Responses drain asynchronously; unread responses have a bounded lifetime. | `incrementalHttpRejectsAmbiguityAndBoundsInput`, split POST, abandoned request and `incompleteHttpExpiresWithoutDispatch` |
| F05: UI reads mutable worker image/dimensions | Acquisition fields are private. UI consumes a detached frame and request-tagged dimension signals, keeps its own image/size, and issues queued commands. Video/phone opening acknowledgment no longer requires synchronous UI calls. | `cameraUiConsumesDetachedFrameMetadata`, remote-source isolation, architecture gate |
| F06: virtual encoder follows wall-clock adjustments | Monotonic clock with deterministic injection. Velocity changes integrate the preceding interval; stop freezes position and resume excludes stopped time. Negative injected deltas cannot rewind the belt. | `virtualEncoderUsesMonotonicIntervalsAndFreezesWhenStopped` |

The HTTP limits apply to Web Control and legacy Blockly, not DXV1 framing.
Legacy remote execution remains an explicit opt-in. Tests use isolated settings,
loopback sockets and simulated or stopped devices, without real robot commands.

## Removal of unused code

Removed seventeen files with no first-party callers, promoted UI widgets or
published SDK contracts: Global, DeltaVisualizer, COMDevice, Layer, TextLayer,
GeistTextEdit and its old highlighter, and AccountWindow/form. The current device
transport, G-Script editor/highlighter and mouse control remain the active paths.

Removed undefined initialization declarations and unused empty APIs:
RemoveTrackedObjects, ReadEncoderWhenSensorActive, RemoveTab,
ExecuteSelectPrograms, RunSmartEditor, ProcessProximitySensorValue and obsolete
settings loaders. Removed DeviceManager::GetCommand, whose unused parser bypassed
current dispatch and indexed unchecked arguments. Also removed the unreferenced
ExecuteRequestsFromExternal parser and its empty Demo hook; current web and
G-Script dispatch retain their supported command interfaces.

Removed the empty legacy Operator Start/Stop controls and handlers. Current
CustomerWorkspace controls are the operational entry point. Existing Operator
settings and Authority display configuration remain readable so old customer
workspaces retain their data; they were not deleted as unused storage.

## Architecture and build protection

Camera acquisition exposes commands and immutable payloads instead of public
mutable fields. HttpRequestParser is a small QtCore-only boundary independent of
UI, device control and workspace persistence. Session shutdown and preflight
retain stable thread/worker handles; preflight recognizes finished workers.

CMake application/core targets and qmake application/test projects promote
behavioral diagnostics: missing returns, self-assignment where supported, and
NULL/numeric misuse. Clang canary compilation confirms rejection of all three.
Architecture negative fixtures protect camera field access, blocking camera UI
calls, numeric zero handling, monotonic encoder integration and asynchronous HTTP
responses. CI repeats camera removal as well as cell teardown.

RobotWindow continues to be a large composition/UI facade. These corrections
reduce concrete acquisition/network coupling; splitting implementation files
alone is not claimed to eliminate all responsibility coupling. Active tracking
contracts and plugins retain their established behavior.

## Verification and limits

Machine-readable results are in `build/audit-fixes-release-tests.json`,
`build/audit-fixes-core.log`, `build/audit-fixes-sanitizers.log`,
`build/audit-fixes-compiler-gates.json` and `build/audit-fixes-verification.json`.
The latter links the tested source fingerprint to the new package manifest.
The complete run is retained, including its UI-theme failures from assertions
that expected synchronous pairing. Those assertions now await the asynchronous
result; the final verification combines the 23 successful suites with the
UI-theme suite rerun successfully three times.

Physical robot/camera/encoder acceptance, a real YOLO model and industrial SDK
runtime, actual Windows/Linux execution, and macOS notarization remain pending.
A native vendor call can still stall its acquisition thread: the editor stays
responsive and close preflight retains the cell until the worker responds.
Force-killing a vendor SDK in a separate process has not been implemented.
