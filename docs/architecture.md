# Architecture

The [codebase strengthening follow-up](codebase-strengthening.md) describes the
current cell controller, expression core, object API and capture process boundary.

## System context

Delta X Software coordinates cameras, image processing, conveyor tracking,
multiple Delta robots, encoders, conveyors, sliders, generic I/O, and G-Script.
Firmware performs low-level motion; certified safety remains outside the desktop
application.

```text
UI / Operator tools
        |
Application controllers and CellSupervisor
        |
Plugin HostContext ---- G-Script ---- Tracking ---- Vision pipeline ---- VariableManager
        |          |                |
        +----------+----------------+
                   |
          DeviceCommandBroker
                   |
             DeviceManager
                   |
      Robot / Conveyor / Encoder / I/O
```

## Dependency rules

1. UI may call application controllers, not hardware implementations directly.
2. Every actuator command is submitted to `DeviceCommandBroker` with an owner and
   origin. Responses return only to that owner.
3. `CellSupervisor` owns cell-level software state and initiates controlled stops.
4. `TrackingManager` owns the legacy tracking/claim path. `VisionScriptBridge`
   owns Object Detector camera snapshots, conveyor queues and atomic pick leases.
   A program uses one claim path for a given object; UIDs are not interchangeable
   between these paths. Shared-camera robot transforms apply at the lease boundary.
5. `VariableManager` is the scoped state exchange; runtime telemetry must not be
   persisted unless explicitly classified as configuration.
6. Camera vendor SDKs remain behind optional plugins and runtime-loaded adapters.
7. External detectors use framed DXV1 messages with frame/request/tracking IDs.
8. Plugins use the permission-checked `DeltaXHostContext` and registered
   extension interfaces. They never receive mutable pointers to application
   managers or bypass the device broker.

## Threading model

- Qt GUI objects remain on the GUI thread.
- Devices, G-Script workers, camera capture, and tracking may run on worker threads.
- Cross-thread calls use queued Qt signals or `QMetaObject::invokeMethod`.
- A `Tracking` instance must be transferred with `Tracking::MoveToThread()` so
  its virtual encoder and timer move to the same worker; UI code must use its
  queued configuration slots and immutable/thread-safe getters.
- Serial/socket objects are created and operated only on their device worker.
  Other threads consume atomic state/position snapshots and submit mutations
  through `DeviceManager` queued slots.
- Mutable collections shared across threads require an owner thread, lock, or
  immutable snapshot; direct widget access from a worker is forbidden.

## Safety and fault policy

A timeout, stale encoder/vision state, rejected ownership transition, or G-Script
fault must terminate the automation path deterministically. A controlled stop
clears pending commands, emits device-specific stop commands, stops active scripts,
and requires operator acknowledgement. It is a process-control safeguard, not a
certified safety function.

## Migration direction

`RobotWindow` and `GcodeScript` remain public compatibility facades, with implementation
units separated by responsibility. New work should extract
cohesive services behind QObject interfaces and tests. Refactoring should be
incremental: preserve behavior, add characterization tests, move one responsibility,
then remove the old path.

## Enforced core modules

| Module | Responsibility | Allowed runtime dependencies |
| --- | --- | --- |
| `DeltaX::Control` | Cell state, command ownership, bounded queues, monotonic deadlines, worker lifecycle registry | QtCore |
| `DeltaX::Persistence` | Interrupted-cycle evidence, run journals, atomic storage primitives | QtCore |
| `DeltaX::Language` | Immutable function/label index and shared lexical helpers | QtCore |
| `DeltaX::Calibration` | Camera calibration math and validated JSON codec | QtCore, OpenCV |
| Desktop composition | UI, G-Script/vision/tracking wiring, configuration adapters, plugins and transports | Core modules plus existing Qt/OpenCV adapters |

Module source membership is explicit in `cmake/DeltaXCore.cmake`. The desktop
links these libraries instead of recompiling their sources. `tools/check-architecture.py`
checks their local dependency closure, rejects UI/transport imports, and guards
known shutdown/deadline regressions. `tools/check-repository.py` invokes this gate.
The checker is intentionally scoped to extracted cores; it is not a whole-program
C++ verifier.

Build and test the cores without the desktop or OpenCV:

```sh
cmake -S . -B build/core -DCMAKE_PREFIX_PATH=/path/to/Qt \
  -DDELTA_X_BUILD_DESKTOP=OFF -DDELTA_X_BUILD_CORE_TESTS=ON
cmake --build build/core --parallel
ctest --test-dir build/core --output-on-failure
```

`RobotWindowRuntime.cpp` is the desktop composition adapter for script/tracking
workers and shutdown. Shutdown closes command admission, stops scripts while
services remain available, then external input, camera, image processing,
tracking coordinator, tracking workers and devices. Capture's blocking encoder
snapshot chain is therefore still valid until capture has stopped. Worker
pointers must never be used to rediscover a QThread after requesting its exit.

The UI sends network mutations to the socket owner via queued calls; its only
synchronous network read is a locked endpoint snapshot. `CameraCalibrationStore`
adapts the pure calibration JSON codec to workspace variables. The interpreter
uses a scoped `ScriptActivity::Ticket` instead of the UI singleton.

A close attempt first stops the cell; if saving fails, it stays Paused and can
be acknowledged after repair. The bounded close preflight then enters Offline, stops GUI timers and asks each
worker to release its resources in dependency order. If a worker stalls, the
close is rejected with its name; its cell and resources remain alive, disabled,
and can retry closing after it responds. No running thread is force-terminated.
The final destructor joins workers synchronously, so callers must use the
preflight before deleting live cells. Third-party plugin destruction and arbitrary
native calls are not given a hard completion guarantee. Offline is
terminal for that cell instance. Recovery exits only through explicit
completion, and Stop during Recovery preserves its lockout. Manual cannot start
AUTO. Paused can return to Ready after all owners finish and the operator's
existing reset/recovery checks succeed. Timeout durations use monotonic time;
wall-clock time is reserved for operator-visible records.

See the [hardening plan and acceptance boundaries](architecture-hardening.md).


Implementation map:

- `RobotWindowProgram`: editor, diagnostics, automation setup and program actions.
- `RobotWindowVision`: camera setup, external vision and calibration UI.
- `RobotWindowDevices`: device/operator controls.
- `RobotWindowWorkspace`: configuration, program snapshots and persistence adapter.
- `RobotWindowServices`: customer/plugin application entry points.
- `RobotWindowLayout`: responsive layout and progressive disclosure.
- `RobotWindowRuntime`: worker composition and orderly shutdown.
- `GScriptRuntimeExpressions`, `GScriptRuntimeControlFlow`, `GScriptRuntimeDispatch`:
  existing interpreter responsibilities; `GcodeScript` retains lifecycle/leases.

These units share the existing facade; file separation is not dependency inversion.
Only the core libraries and tested adapters above are enforced boundaries.
See [current verification and remaining acceptance](architecture-completion.md).


## Composable automation

`AutomationWorkflow` is a QtCore model/compiler between operator setup and
G-Script. Its versioned document owns workers, a typed step tree, reusable
procedures and calibrated operations. `StepSpec` is the single registry for
field defaults, inspector widgets and validation. `AutomationWorkflowDialog`
is a QtWidgets adapter; it stores drafts/library through VariableManager and
asks RobotWindow to install validated programs. The compiler has no UI or
device-driver dependencies.

Control flow is independent of the twenty recipe kinds. Existing
`AutomationRecipe` motion/vision compilers are operation adapters: their helper
functions are lifted and namespaced, calibration guards retained, and tray
indices initialized once per worker run. Workflow source embeds its canonical
document and source seal; production admission regenerates it and verifies
live calibration bindings. Editing generated code requires regeneration.
Prepare/Shutdown run separately from concurrent Production workers.

Runtime execution, resource leases, object/pocket claims, checkpointing and
controlled Stop remain in the existing runtime/control plane. The workflow
compiler validates graph structure, call depth, bounded repetition, resource
reacquisition and compatible output Stop policies. Generic I/O stop commands
are registered with DeviceCommandBroker; calibrated grippers retain their
state. Drafts and multiple workflow documents are cell-scoped byte arrays in
the existing durable workspace store, not a separate persistence subsystem.

See [the operator guide](workflow-composer.md) for limits and preview semantics.

## Phone Web Control

`WebControlServer` owns the cell's HTTP listener, bounded incremental parsing,
embedded mobile assets, access-key rotation, same-origin API checks and action
sequence/result cache. It runs on the external-input worker thread and exposes
only typed state/action signals. Phone LAN access is opt-in for the current
session and is independent of the external-vision listener.

`RobotWindowWebControl.cpp` adapts these requests on the GUI thread. State is
read from the existing cell/workspace services; job validation and Stop share
the Operate path. Manual actions acquire the existing broker lease and wait for
device responses. Jog uses Position → acknowledged G90 → one G01 → Position,
with finite step/feed bounds and the normal motion-limit guard. Access generation
and monotonic dispatch deadlines reject revoked or delayed queued requests.
UI controls also expire on stale state and never automatically replay an action.

`Jogging.html` and `resources/web-control/` are self-contained mobile assets;
there are no inline scripts, CDN dependencies, raw G-Script submissions or widget
name dispatches in the authenticated phone API. Legacy remote control retains
its independent default-off opt-in. See [Phone control](web-control.md).

### External socket control

`SocketControlApi` owns DXS1 framing, authentication, transient permissions, request/replay limits, subscriptions and cancellation on the cell input thread. `SocketConnectionManager` selects DXS1 or legacy DXV1 on the existing cell TCP listener. `RobotWindowSocket` adapts typed requests to the cell controller, command broker, scoped variable store, saved programs and VisionScriptBridge on the GUI thread. Queued dispatch checks a monotonic admission deadline, access generation and live request ticket. Device commands retain broker ownership until response/timeout; disconnect cancels their owner and requests a controlled stop. Vision ownership belongs to the connection and is cancelled/quarantined on disconnect. Socket access keys are generated per run and never persisted in workspace variables.

External detectors attach per camera through DXS1. `ExternalDetector` owns exclusive session bindings, one-frame tickets, freshness, schema validation and local process lifecycle on the GUI thread. `VisionCameraWorker` prepares app images and admits correlated external observations through `MultiVision::Engine`, sharing mapping, tracking, counting and inspection. The Socket adapter performs authenticated dispatch; external clients never assign tracking UIDs or bypass claim/recovery checks. Own-camera captures reserve a server time before exposure and return prepared pixels with an image-size contract.
