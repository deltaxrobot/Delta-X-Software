# Architecture hardening — 2026-10-07

Historical first-pass record. The [2026-10-08 follow-up](architecture-completion.md)
supersedes the remaining-code-debt section below.

## Objective and scope

Strengthen the existing desktop product without replacing its working robot,
vision, calibration, G-Script and project formats. This change does not add a new
workflow or a parallel device abstraction. The plan and implementation are one
change set, with the gates below deciding whether it is ready for local use.

## Plan and implemented changes

| Finding | Implementation | Verification |
| --- | --- | --- |
| Workers could be deleted between `worker->thread()->quit()` and a subsequent `worker->thread()` lookup | Stable thread registry; no worker dereference after shutdown starts | Dependency-order test repeated 30 times; application teardown with active scripts |
| Tracking coordinator can block waiting on tracking workers | Shut down sources, processing and coordinator before tracking workers | Real nested blocking calls during shutdown |
| Device deletion was queued before retrieving its thread handle | Capture handle first; worker deletion is connected to `QThread::finished` | Cell teardown joins device manager and its child workers |
| Script camera callbacks had no receiver context | Bind callbacks to the desktop receiver; device response forwarding uses the manager's context | Worker-originated Resume/Pause changes the GUI timer |
| Recovery/Offline could be escaped through general mode setters; an older queued reset could finish a later recovery | Explicit allowed transitions and reset revision check | Control-plane transition regressions |
| Command timeouts used wall-clock time | Broker-local monotonic elapsed clock | Existing command timeout/queue tests plus architecture gate |
| Core code was built only as part of the desktop executable | `DeltaX::Control` and `DeltaX::Persistence`, both QtCore-only, with a desktop-free build | Debug CMake build + CTest, desktop release build, qmake compatibility |
| Runtime composition was embedded in the main UI implementation | Dedicated `RobotWindowRuntime.cpp` for lifecycle/script/tracking wiring | Full application integration suite |
| Layering rules existed only in prose | Checked module membership, local include boundaries, forbidden UI/hardware dependencies and lifecycle patterns | Architecture checker, negative-fixture tests, repository CI |
| A rejected close could strand a still-open cell Offline | Stop before saving; enter Offline only when destruction commits | Failed-save repair requires explicit acknowledgement, then software-only execution succeeds |
| A deadlocked test could stall the runner indefinitely | Per-executable timeout, nonzero outcome and retained partial diagnostics | A deliberately stalled subprocess test |
| A slot was incorrectly connected as if it were a mapping signal | Remove the redundant invalid connection; keep the existing mapper signal | Application startup/integration tests |

## Acceptance gates

- Both core tests build and run with only QtCore/QtTest; OpenCV and desktop Qt
  modules are not discovered in this configuration.
- The desktop builds against these same libraries, with no duplicate source or
  moc ownership. The qmake project remains supported.
- All available automated test suites pass. Optional vendor hardware/model
  tests report skips explicitly; skips are not hardware acceptance.
- Cell deletion during an active computation does not hang or leave running
  threads. Producer/coordinator dependencies remain available until their
  callers have stopped.
- Existing project/draft persistence, recovery, generated automation scripts,
  feeder-to-tray and level/inclined conveyor-to-box simulations continue to pass.
- Repository, architecture, release metadata and whitespace checks pass.

## Deliberate boundaries

This is a modular desktop application, not a set of distributed services. Keep
one command broker and supervisor per cell, and keep plugin/hardware I/O behind
their existing adapters. Do not add a second event bus, service locator, scheduler
or storage format without a concrete requirement and migration tests.

`WorkerThreadGroup` owns lifecycle ordering, not QObject ownership. QThread
objects remain children of the desktop composition root. Worker QObjects are
deleted on their own thread at `finished`; the registry retains independent weak
thread handles. Synchronous shutdown requires responsive worker loops; it never
force-terminates a thread or deletes a running QThread to hide a timeout.

Runtime queues and leases are not a restart plan. Persistent checkpoint evidence
requires operator reconciliation; it must never automatically replay motion.

## Remaining architectural debt and release limits

`RobotWindow` and `GcodeScript` remain large legacy adapters. This change extracts
runtime wiring and enforces two real core boundaries; it does not claim that all
legacy UI, storage and transport coupling has disappeared. Camera calibration's
legacy VariableManager adapter and direct web-server UI access remain candidates
for separate, characterized extractions. Keep new domain decisions out of these
adapters and migrate one responsibility at a time.

The earlier isolated shutdown crash was not reproduced reliably. This change
removes a concrete use-after-free race and adds repeatable regression coverage;
it does not assert that every possible shutdown failure has been proven absent.
A camera/vendor call that never returns can still delay shutdown. Hardware soak
and power-loss acceptance, Windows/Linux execution, collision planning and
certified safety are outside the local macOS test evidence.

See [architecture](architecture.md) for ownership and build commands and
[tests](../tests/README.md) for the reproducible regression entry point.

## Local verification result

On macOS ARM64 with Qt 6.10.1:

- Core-only Debug CMake build: both CTest suites passed.
- Desktop Release CMake build: passed; application links both extracted cores.
- Full available qmake regression run: 24 suites, 627 QtTest passes, zero failures
  (QtTest totals include suite setup/cleanup). DXV1 Python tests: 3 passed.
- Contributor tooling: 10 tests passed, including negative architecture fixtures
  and timeout behavior.
- After the final runtime-file extraction: the application integration target was
  rebuilt and the focused teardown/storage/recovery selection passed (8 QtTest
  passes). No invalid mapping-signal connection warning remained.
- Architecture, repository, release metadata and whitespace checks passed.
- Explicit skips: optional real YOLO model, live Orange Pi endpoint, and the
  entire optional industrial-camera-runtime suite without its vendor plugin.

Build logs are under `build/architecture-*`; they are local verification
artifacts, not source dependencies. CI has been updated, but remote CI results
and Windows/Linux executions have not been observed in this session.
