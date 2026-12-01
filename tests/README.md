# Test suite

Run the complete suite from the repository root:

```powershell
python tools/run-tests.py
```

The runner locates Qt/MSVC, creates out-of-source builds under `build-tests/`,
executes every QtTest binary, then runs the DXV1 Python protocol tests. Use
`python tools/run-tests.py --help` for filtering and CI options.

The `deployment` suite verifies typed cell bundles, embedded assets, transactional
failure, checksum validation, Simulation on import, atomic settings backup and bounded
journals. Application integration tests cover stable project identities, program
persistence, device scopes, Home context changes and runtime editor preferences.

The `cell_recovery` suite exercises interrupted command intent across store reopening,
multiple held tools, stage/UID validation, idempotent outcomes, damaged-file archival,
write failure, exclusive process ownership, named resource ordering and CSV/JSON reports.
`gscript_runtime` verifies that a checkpoint write failure prevents device dispatch and
that two workers serialize a shared station. `cli_integration` reopens an interrupted
cell, enters manual recovery, blocks a plain reset and confirms reviewed outcomes in
the actual Recovery dialog. It also opens Production history. All use temporary stores
and mocked or blocked hardware commands; they do not validate physical power loss.

The `mouse_jog` suite exercises jerk-limited look-ahead, corner speeds, ordered
paths, a two-command FIFO, delayed acknowledgements, low-feed time budgeting,
exclusive ownership, fault quarantine, XY/wheel input, reversal/braking and
dialog-close cleanup. Continuous-capture tests inject relative input to request
120 mm across multiple planning horizons and check focus/Esc and capture-failure
cleanup. They do not exercise native Windows cursor capture. The suite uses a
timed controller emulator and never moves hardware.
The live-follower tests measure acknowledged-endpoint lag for moving straight
and curved targets and check prediction expiry, bounded feed, final settling,
unsplit terminal braking and release while velocity prediction is active.
Live-follow settling is checked against `Limits::minimumLength` (0.201 mm),
including a stable empty queue after prediction expires. Sub-minimum stationary
corrections are intentionally not emitted; representable fixed-path endpoints
retain their stricter position checks.
The latency scenario uses a normal Qt event loop and precise input/device timers,
and reports the maximum input sampling gap alongside the measured endpoint lag.

The `phone_camera` suite tests the local HTTPS server with ephemeral credentials:
pairing authorization, single-phone ownership, correlated JPEG delivery, stale
frames, size limits, timeout and session revocation. It needs a Qt TLS backend
and OpenSSL on PATH for test certificate generation; it never modifies trust
stores or uses a physical phone. Actual mobile browser permissions and certificate
installation still need a phone acceptance test.

The `filter_worker` suite covers the image-filter boundary independently of the
UI thread, including malformed settings and blur-kernel normalization.

The `device_state` suite guards the cross-thread device snapshot contract so
status reads never create or touch a serial/socket object from the wrong thread.
It also checks robot auto-connect ordering and, on Unix, uses pseudo-terminal
controllers to verify immediate replies, boot delays, fragmented/multiline
responses, stale cache fallback, wrong-device rejection and the scan timeout.
These tests never open a physical device.

The `plugin_contract` suite validates the versioned SDK metadata independently
of any vendor camera runtime.

The `block_programming` suite verifies the block catalog, templates, nested
document round trips, input bounds, structural/process diagnostics, and that
generated templates pass the real G-Script analyzer.

The `plugin_manager` suite builds real API v2 and v3 libraries. It verifies
backward-compatible discovery, permissions, lifecycle, G-Script/device/service
registration, events, commands, project-scoped settings, disabled IDs,
duplicate rejection, missing directories, reverse cleanup, and unload on every
supported operating system. It also loads the bundled Block Programming plugin,
creates its native panel, and exercises its catalog/template/compile commands.
`gscript_runtime` also executes a dynamically
registered primitive and stores its result in a project variable.

The [G-Script command tour](../docs/gscript-command-tour.md) is executable test
data in `script-example/gscript-command-tour/`. `gscript_runtime` runs the command-tour
files with isolated variables, temporary mapping files and mocked asynchronous
hardware responses. It also checks example coverage against the registered
keywords, M98 targets and numeric-function dispatch table. `cli_integration`
runs the software-only language/math files through the real application bridge.

The industrial camera runtime test is executed when a built plugin is available.
Use `--require-industrial-plugin` in release validation when skipping it must fail.

`tests/tests.pro` is also provided for IDE discovery and aggregate qmake builds;
the Python runner remains the canonical build-and-test entry point.

## UI regression checks

The Robot panel tests also exercise `RobotPanelLayout` without device objects:
Control/I/O/Setup at 380, 480 and 720 logical pixels; 3 and 6 axes; both themes;
no horizontal overflow or jogging/step-selector overlap; unchanged I/O parent
lookup and no Home/jog/output activation while arranging or navigating the UI.

For native visual inspection, launch the built `tst_ui_theme` executable with
`--robot-preview` (without `QT_QPA_PLATFORM=offscreen`). It opens only the Robot
form, with no device objects, project persistence, or hardware command bindings.
This preview does not replace integration checks in the full application.

The `ui_theme` suite covers Dark and Light control geometry, semantic button
contrast, disabled states, SVG indicator resources, syntax colors after theme
switching, jogging bounds, and navigation text width. It loads the real Designer
forms plus the real settings panel and generic dialog. Device/canvas/editor
widgets in the form preview use lightweight stand-ins: no robot, encoder,
camera, project runtime, or motion worker is started. Settings use a separate
Qt test-mode application identity, not the user's Delta X configuration.

`cli_transport` covers fragmented messages, malformed/oversized requests,
streaming results and exclusive endpoint ownership. `cli_integration` loads
the actual RobotWindow with isolated settings, runs software-only programs,
and checks completion, Stop, disconnect cancellation, busy-worker rejection
and unsaved editor protection. No motion commands are used.

To also generate preview images on Windows:

```powershell
$env:QT_QPA_PLATFORM = 'offscreen'
$env:DELTA_X_UI_SNAPSHOTS = "$PWD/build/ui-audit"
python tools/run-tests.py --test ui_theme
```

Run the same test with `QT_SCALE_FACTOR=1.25` and `1.5` in separate processes,
and use separate snapshot directories when comparing output. Unset these
environment variables before launching the interactive application. The test
runner is also supported from other shells using their normal environment
variable syntax.

These previews cover the Program, Vision, Calibration, Drawing, device, and
main shell forms, including settings categories and the image filter dialog.
They also verify navigation icon colors after live theme/selection changes and
readable foreground colors on the settings color swatches. They do not instantiate the
production workspace controllers. They cannot verify dynamic plugin canvases,
camera streams, native title bars, multiple-monitor placement, interactive
splitters, or physical jogging. Validate those manually with hardware outputs
disconnected before approving a release.

## Drawing regression suite

`python tools/run-tests.py --test drawing --jobs 4` covers mm coordinates,
mouse-drag completion, undo/redo, view transforms, document validation,
PNG/SVG conversion, raster row separation, sloped-plane clearance, G-code
feed rates, laser-off ordering, settings round-trips and panel geometry.
These tests never connect to or move a robot.

### Orange Pi camera

`--test orange_pi_camera` runs a local Engine.IO/Socket.IO stub and verifies
JPEG decoding, bounded requests, heartbeat, errors, reconnect and camera-source
isolation. The `liveReadOnly` case is skipped unless `DELTAX_ORANGE_PI_TEST_URL`
is set. See [Orange Pi camera preview](../docs/orange-pi-camera.md).

### Orange Pi robot transport

`--test device_state` exercises the ordinary robot TCP transport and its
firmware identity check. The Orange Pi forwarding service has independent
serial/socket tests in the backend repository. See
[Orange Pi robot connection](../docs/orange-pi-robot.md).

The complex G-Script regressions cover cooperative Stop/restart, nested and recursive functions, early return, block unwind, expression FOR bounds, quote-preserving protocol payloads, live bracketed waits, bounded retry outcomes, invalid numeric inputs, and two real worker threads performing 100 atomic shared-variable updates. `cli_integration` runs the software-only state-machine example through RobotWindow and tests Stop during an infinite computation loop. No physical robot is moved.

The `automation_setup` suite covers the [20-workflow setup](../docs/automation-setup.md),
JSON validation/import disarming, independent 3–6 axis workers, camera binding validation
and dialog interactions. `gscript_runtime` executes all 20 recipes in dry and mocked
operational modes, plus real vision-bridge scenarios with synthetic frames/encoders.
`cli_integration` checks the Program button, new worker creation and preservation of
the existing editor. These suites do not operate physical hardware.

Calibration regressions cover all 20 recipes with synthetic Teach/Check evidence, bad residuals and degenerate references, joint-space TCP compensation, rotated tray commands, camera delay without accumulated compensation, profile/source changes, and Apply/save/import UI behavior. The optional `CALIBRATION_SCREENSHOT` path saves the calibration panel during its UI test. See [calibration workflow](../docs/automation-calibration.md).


Storage regression checks in `deployment` cover failed writes without false success,
retry after repair, isolated preferences restore (including legacy mixed backups),
workspace memory/disk restoration, conflicting writers, backup failure, SHA-256 checks,
20-version retention and automation draft migration. `cli_integration` verifies Save
during a running software-only program, rebuilds editors after version restore, and
ensures failed writes cannot close a cell or the application. These tests use isolated
application identities and do not connect hardware.


The feeder-to-tray journey is covered by `cli_integration` using actual generated
camera pixels, Object Detector/tracker, G-Script, broker and checkpoint storage.
It covers placement, grip retry, refill, jam, camera failure, stop while holding,
stop during feeder pulse, reconciliation and reopening. `multi_camera_vision`
also covers virtual motion/contact guards and independent scenes.
See `docs/feeder-tray-validation.md` for reproduction and simulation boundaries.


## Architecture and lifecycle regressions

`python tools/check-architecture.py` enforces the extracted QtCore boundaries;
`python -m unittest discover -s tests/tooling -p 'test_*.py'` also checks that
forbidden dependencies and stalled executables are rejected. The core-only
CMake/CTest command is in `docs/architecture.md` and runs in repository CI.

`control_plane` exercises Recovery/Offline lockout, stale reset callbacks and
30 shutdowns with real blocking camera/coordinator/tracking dependencies.
`cli_integration::activeCellShutdownJoinsEveryWorker` closes 12 real cells during
an infinite cooperative script and verifies worker/thread destruction and GUI
camera timer affinity. It never connects physical hardware.

The canonical runner bounds each test executable to 900 seconds by default.
Override with `--test-timeout SECONDS` for measured slower environments. A timeout
fails the suite and preserves the QtTest result file and partial process output;
it does not silently skip the test. Build steps retain their normal build-tool
behavior. Core CTest cases have a 60-second deadline.


## Repeatable lifecycle checks

The runner can repeat a suite or selected QtTest functions in fresh processes,
retain every iteration's log, and write a JSON report with platform/build details,
executable SHA-256, timing, exits, skips and requested cases. It stops repeating a
suite after its first failure. Timeouts fail the run and preserve partial logs.

```sh
python tools/run-tests.py --test cli_integration \
  --case stalledCaptureVetoesDestructionWithoutFreezingGui \
  --case activeCellShutdownJoinsEveryWorker \
  --case workspaceSaveDuringRunAndVersionRestoreRebuildsEditors \
  --repeat 25 --test-timeout 180 --report build/shutdown-report.json
```

The stalled-camera test deliberately holds a real application worker, checks GUI
heartbeats and bounded close rejection, verifies new G-Script admission is denied,
then releases it and retries destruction. Each teardown case creates/deletes 12
cells while their scripts run. This is software stress coverage, not a substitute
for continuous hardware operation or driver isolation in another process.

Core address/undefined-behavior sanitizers:

```sh
cmake -S . -B build/core-sanitized -DDELTA_X_BUILD_DESKTOP=OFF \
  -DDELTA_X_BUILD_CORE_TESTS=ON -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer" \
  -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
cmake --build build/core-sanitized --parallel
ctest --test-dir build/core-sanitized --output-on-failure
```

See the [customer-cell acceptance matrix](customer-cell-acceptance.md) for checks
that require actual devices. Passing software tests must not mark those rows passed.

Capture containment and load regression: run `multi_camera_vision` with
`--case captureProcessContainsFaults --case manyCameraWorkersCoalesceAndKeepIndependentTracking --repeat 3`.
These use actual faulting child processes and simulated frames; they do not
access real USB cameras or substitute for physical shift-duration acceptance.

Web Control transport tests in `socket_vision_protocol` cover authentication, origin
and duplicate-header rejection, embedded mobile assets, invalid actions, replay
prevention beyond the result cache, access revocation and request cleanup. The
`phoneControlUsesBrokerAndSimulationFeedback` and
`phoneJobRejectsChangedOrUnsavedPrograms` cases in `cli_integration` exercise the
real HTTP-to-broker adapter with simulation, position-before-jog ordering, Home,
I/O, Stop/Acknowledge and saved-program validation. For local browser QA, run that
binary with `--web-preview` and set `DELTA_WEB_QA_URL_FILE` to an output path; it
creates a separate temporary Training workspace and writes the local access URL.
These checks do not move hardware or certify actual phone/network reliability.

DXS1 socket integration: `socket_vision_protocol` exercises authentication, permissions, fragmented/coalesced frames, replay IDs, revocation, bounded queues and stop reserve alongside legacy DXV1. `cli_integration::socketApiControlsSimulationAndProtectsPrograms` covers typed/batch variables, protected keys, raw robot commands, saved source revisions, program create/start/stop and live subscriptions in a simulated cell. Run `python3 tests/tooling/test_socket_client.py` for the shipped Python client framing/events/disconnect checks.

External detector coverage: `multi_camera_vision` checks mapping/tracking/inspection, owner isolation, frame tickets, schema and own-image Review. CLI cases `socketExternalDetectorsFeedIndependentCameraPipelines` and `externalLocalExampleSurvivesTestAndResume` exercise authenticated TCP, two camera workers, the shipped Python example, Test/Resume and process stop. Python SDK framing/correlation is tested by `tests/tooling/test_socket_client.py`.
