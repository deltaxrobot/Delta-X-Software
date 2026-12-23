# Changelog

All notable changes will be documented in this file. The project intends to use
semantic versioning after the first governed public release.

## Unreleased

### Added

- An experimental Windows 7 SP1 x64 portable build uses a separate download
  and does not install updates for modern Windows.

- Releases include a macOS package for Apple silicon Macs: a DMG signed with
  the project's Developer ID and notarized by Apple, so Gatekeeper opens it
  without a warning. Open the DMG and drag Delta X Software to Applications.
  It also contains `delta-x-cli`. Intel Macs still build from source.

### Fixed

- The Vision toolbar opens the source menu when offline and the file picker
  for test media. It no longer sends both actions back to the Image step.

- Project saves preserve small perspective coefficients and measured
  calibration points. Derived OpenCV matrices and calculated mapping
  statistics are kept in memory.

- The Program terminal limits messages without line breaks and releases
  project references when tabs close.

- Tracking retires old runtime rows in one transaction with the new list
  count. Clearing the list preserves stored operator settings.

- Tracking uses linear temporary storage for global matching and avoids
  processing a square table of dummy objects when the scene changes quickly.

- Creating a G-Script file in the explorer preserves existing programs and
  reports invalid names and write failures.

- The Variables tree and G-Script suggestions coalesce repeated worker updates
  while the interface is busy, reducing memory use during telemetry bursts.

- Each device connection limits its waiting queue to 64 requests and rejects
  expired commands before transmission. Timeouts use a monotonic clock.

- Release message logs rotate at 4 MiB and retain one previous file.

- The External Device receive view continues updating across midnight and
  samples each project independently.

- Serial and TCP device connections close with a diagnostic if a single
  reply exceeds 64 KiB before its line feed.

- The Variables tree removes deleted values and empty folders during operation.

- Closing a Vision image view releases its scene and final frame. Reopening
  projects repeatedly no longer retains those images in memory.

- On macOS the app no longer writes into its own application bundle, which
  broke its code signature and could cost it the camera permission. Operator
  settings (`customUI.ini`), saved camera images and the message log now live
  in `~/Library/Application Support/DeltaXRobotics/DeltaRobotSoftware`, like
  G-code programs already did. Operator settings saved by an earlier version
  are copied there on first start; images saved by an earlier version stay in
  the old app and can be copied over by hand (see
  [platform setup](docs/platform-setup.md#where-the-macos-app-keeps-its-files)).
  Other platforms keep these files beside the application.
- Operator settings are read from the same file they are saved to. Before, they
  were read from the working directory, so a start from another folder showed
  the default operator password and empty lists.

## [2.4.0] - 2026-12-11

### Added

- An X Encoder linked to an X Conveyor can be connected from the Encoder page.
  The two are one controller board, so **Connect** there opens the conveyor's
  connection, and both pages control the board through it. Before, the
  Connect button was hidden on a linked encoder.

### Changed

- Mouse Control is now a map of the robot's reach seen from above, with a Z
  bar beside it. Hold the left button on the map and the tool goes to the point
  under the pointer; release and it stops. Targets outside the reach stop at
  its edge instead of ending the session, and the wheel never takes the tool
  below the Z floor set under **Settings**. The map shows where the robot is
  before you press. Delta X 1 and Delta X S need their reach entered once.
  The click-to-start pad, the Normal/Fine sensitivity and Windows screen-edge
  tracking are removed.
- Mouse Control has a **Place** mode: click the map to set a target, then
  press **Go** or Enter, or double-click. The robot moves only on Go, and Esc
  or **Stop** halts it. Targets snap to the points taught under Geometry and to
  a grid; hold Alt to place freely. In **Follow** mode, holding the Z bar moves
  Z only. The map can be turned in 90° steps to match where the operator
  stands.

- A robot no longer has to be reconnected after **Stop**, a timeout or an
  interrupted query. The software checks the robot (`DeltaState`), throws away
  late replies, and accepts commands again once the robot is idle, usually
  within a second. Reconnecting reset the Delta X 2 controller and lost its
  position. **Reconnect robot** appears only if the robot does not answer or
  reports Stop or Pause.
- On Delta X 2 and Delta X 3, a slow move that runs past the 5-second command
  timeout no longer faults the cell while the robot reports that it is still
  moving.
- The plugin manager moved from the **Plugins** tab beside Program, Vision,
  Geometry and Drawing to **Settings > Plugins**. It shows the plugins of the
  selected project. Turning plugins on or off and granting permissions work as
  before; Block Programming is still turned on there.
- The **Setting** button is back on the left bar. Before, the settings page
  could be opened only from **Help > Update Settings...**.
- The settings page now shows only settings that take effect: **General**
  (theme and automatic updates) and **Plugins**. The Device, Camera, Editor,
  Advanced and Authority tabs and the other General fields (language, startup
  tips, auto-save, Python path, recent files) are gone. The application never
  read them, so changing them did nothing. The admin password there did not
  protect anything; operator mode keeps its own password. Values already in
  `settings.ini` are left in place and ignored. The external detector's Python
  is chosen under **Vision → Parts → External Script**, as before.

### Fixed

- On an X Conveyor, the mode sent with `M310 3` is now called **Input
  Control**, as in firmware 2.1.1: the controller's input pins and the encoder
  buttons drive the belt. It was called **Potentiometer**, which is the name
  only a Desktop Conveyor uses for it.
- The encoder configuration answer to `M318` is now understood when the X
  Encoder is in button mode (`M316 3`). Before, the app did not take it as the
  answer and the request ran into its timeout.
- A Multi-Tool job whose Blob tools were sampled on a different image size, for
  example on another camera, no longer shows **Camera issue** on the **Image**
  step. The **Parts** step now names the tool and both image sizes and asks you
  to sample it again.
- A camera with no saved **Target rate** now captures at 10 FPS instead of
  2 FPS, so the live image no longer looks jerky. Saved rates are kept.
- The application builds against OpenCV 5 again, so on macOS
  `brew install opencv` works. Lens calibration and the dataset image filter
  had stopped compiling with it. OpenCV 4 is still supported.
- Closing a project window no longer crashes the application now and then.
  While the worker threads were stopped, a worker that its thread had just
  deleted could be read again. It happened most often on a busy computer.
- On the **Drawing** page, **Send to G-code Editor** is shown as the main
  action, in the accent colour. The style was set after the button had been
  drawn, so it looked like an ordinary button.
- With **Wheel Z** on, moving the pointer no longer makes Z drift further on
  each move: the wheel offset now counts from the Z where the hold started.
- **Format code** keeps every `GOTO` on its statement. When a numbered line
  was followed by lines without a number, the jump moved to one of those
  lines. It also no longer removes the first word of a line that starts with
  a capital `N`, such as `Notify("door open")`.
- **Format code** no longer switches the line numbers beside the program to
  the smaller interface font.
- Information messages now reach `mylog.txt`; until now only debug, warning
  and error messages were written there.
- On Windows, the executable built with CMake carries the Delta X icon in
  Explorer and on the taskbar.
- The G-Script help no longer lists `#cloudPointGetLabel` and
  `#cloudPointGetStats`. Programs could never call them.
- Saving a position variable no longer overwrites another declaration whose
  name starts with the same letters: saving `#Pick` used to replace the line
  `#PickPoint = (...)`.
- A position variable name typed without `#` now gets one in the program, so
  the declaration matches the variable the program reads.
- A `LABEL` or `FUNCTION` line that starts with a line number, such as
  `N40 LABEL Ahead` or `N70 FUNCTION Mark(#value)`, is now found. Before,
  `JUMP Ahead` went on with the next line instead of jumping, and a call to
  `Mark()` stopped the program with "Undefined function call", although the
  syntax check accepted the program.
  A line that starts with a word beginning with N, such as `NEXT LABEL x`, is
  no longer taken for a numbered line.

## [2.3.2] - 2026-12-05

### Fixed

- On macOS, opening a project could show its tab name but leave the workspace
  blank. The device controls and program editor now appear inside the tab.

## [2.3.1] - 2026-12-05

### Added

- Closed projects can be reopened from **Open project**. Their programs,
  worker file paths and camera calibrations are kept when tabs are closed,
  added or renamed.
- Device pills open their controls directly. Mouse Control is available in
  Manual control, and phone users can open the tablet feeder from Web Control.

### Changed

- **Web Control** is now opened from **Phone control** in the status bar,
  next to the project socket address, instead of from one robot's control
  tabs. While phone access is on, the button turns green and shows how many
  devices are paired, also when another project has phone access on.
- The **Phone control** dialog lists the paired devices with their type,
  address and pairing time, and **Disconnect** ends one device's session
  without turning phone access off. **Open on desktop** is now the link
  **Open on this computer**.
- Robot control on the phone says why jogging is unavailable, above the jog
  pad: no robot online, the selected robot offline, or the cell not Ready.
  An offline robot is shown once, in the state line, in a warning colour.
- The 50 and 100 step sizes are marked, and selecting one shows that each
  tap moves that far.
- On a portrait tablet, Robot control uses the full width with a larger
  jog pad. On a landscape tablet the XY pad stays close to square.

### Fixed

- Run and CLI execution use the robot selected in Program even while a
  different robot is selected in Device.
- Project Save reports write errors. Restoring preferences preserves project
  data and rejects invalid backups.
- The **Phone control** dialog keeps its full width, so the hint and the QR
  no longer change the dialog width.
- The motion setting list in Robot tools on the phone no longer cuts off its
  names.
- The phone pairing screen names the **Phone control** button.

## [2.2.1] - 2026-12-03

### Changed

- A downloaded and verified update now stays in the status bar with a
  **Restart to install** button until it is installed or hidden, instead of
  a message that disappeared after 12 seconds. Closing the app while an
  update is ready offers **Install and restart** when no program is running
  and no control device is connected.

### Fixed

- The app builds again with OpenCV 5 and with Qt 6.2.

## [2.2.0] - 2026-12-03

### Changed

- **Stop** on a running program now finishes the robot move in progress and
  then stops the program, without an emergency stop. The button shows that the
  program is stopping; press **Stop** again to stop at once. A conveyor that
  the program started is still turned off.
- **Object Detector** is now **Vision**, and a detector profile is now a
  **Job**, selected at the left of the Vision toolbar. Job names such as
  `detect0` and all G-Script vision commands are unchanged.
- Vision setup follows five steps shown above the image: **Image**, **Parts**,
  **Calibration**, **Output** and **Run**. Each step shows whether it is ready
  or needs attention, and the tools above the image belong to the selected
  step. These steps replace the Detect, Camera, Track and Objects tabs.
- When tracking cannot start, **Start tracking** opens the step that is
  missing and shows the reason. The **Run** step shows the same reason with a
  button that goes to the step to fix. Requirements are now checked in step
  order: camera, calibration, tracking list, belt.

### Fixed

- The camera image no longer freezes the app at some panel sizes. While the
  image is fitted to the view, scroll bars stay hidden, so fitting can no
  longer alternate with showing and hiding them.

### Added

- Windows x64 per-user setup with a Start menu shortcut and an Apps & features
  entry. It needs no administrator access and uses the existing in-app updater.
- **Multi-Tool** Vision jobs find several kinds of parts in one image, each
  with its own tool and type number, for example one Color Blob tool per color.
  See `docs/detector-tools.md`.
- **Geometry** workspace for saved points, vectors and camera-to-robot
  transforms. See `docs/point-tool-calibration.md`.
- **Encoder Pick Check** records how well the encoder predicts a pick position
  on a moving belt, as CSV, without moving the robot.
  See `docs/encoder-pick-check.md`.
- **Web Control** opens phone access from the desktop with a QR code, and
  **Turn off phone access** closes it again.
- Example program `script-example/robot-workshop/04-table-color-sort.gcode`
  for sorting parts by color on a table.

## [2.1.1] - 2026-12-02

### Fixed

- Refine Delta X 2 conveyor synchronization when the firmware timer
  quantization makes arrival-time prediction alternate between two estimates.
  Evaluate every candidate against the same motion-queue snapshot and retain
  the best evaluated target.
- Fix OpenCV 5 chessboard header compatibility and allow the Windows release
  workflow to retry packaging an existing tag without moving it.

## [2.1.0] - 2026-12-02

### Added

- The official Windows x64 portable package can check GitHub Releases,
  download and verify a new stable package, and install it at a confirmed
  restart without opening a browser.
- The local MCP interface exposes project, script, device, vision, tracking,
  drawing, and plugin operations without requiring UI interaction.

### Fixed

- Mouse Control starts in pad mode on Windows and recovers safely when
  relative capture fails or does not receive input.
- The release workflow verifies the uploaded archive digest before publishing
  it as the stable update.

### Delta X 2 move timing

- Replace the Delta X 2 move-time estimate with `DeltaX2MotionModel`, a replica
  of the `deltax2` firmware planner, step-limited segments, SmoothStep interrupt
  ramp, early `Ok` (AlmostDone) and maple timer quantisation. It matches the
  firmware sources exactly in a host harness (`tools/deltax2_firmware_truth`).
- `G01 ... SYNC` on Delta X 2 keeps `W` and `F`, predicts from the real start and
  end points including the move still queued in the firmware, and the
  synchronisation search is bounded for every robot model.

### G-Script live tuning

- Tune coordinates (`X Y Z W U V`) as well as feeds with the dial while a
  program runs. A coordinate switches only at the back-edge that starts a new
  pass of the loop running it, including moves in functions and O-subprograms
  it calls. Calls are resolved the same way the runtime resolves them, and a pass
  is identified even when label blocks are entered and left with JUMPs. Values
  that took effect are written back into the program as unsaved edits.
- The value dial floats compactly at the editor's top-right. Run status and cell
  state share one line, and diagnostics no longer open the Inspect pane by
  themselves (the button shows their count).

### G-Script hardening

- Correct inline control flow, function and subprogram return state, quoted
  payload handling, and deferred condition evaluation. Local-only loops yield
  cooperatively so Stop can be processed.
- Share lexical helpers and built-in command contracts across analyzer, editor,
  and runtime. Reject jumps across block/branch/function/subprogram scopes and
  restore loop scopes on BREAK/CONTINUE.
- Fault on invalid numeric expressions or primitive arguments and retain source,
  device, command, and call-stack diagnostics.
- Quarantine ambiguous device responses after interruption or timeout until a
  fresh transport session. Correlate tracking completion before publishing a
  worker's result snapshot; run camera timer operations on the window thread.
- Add actual worker-thread integration cases and an acceptance checklist that
  separates software validation from supervised physical commissioning.
- Add `python start.py`, compiled source revision display, and local CLI
  `--version` / `--build-info` to identify the checkout being tested.

### Fixed

- OpenCV 4.5.4 builds use the phone-camera link fallback; QR generation requires
  OpenCV 4.5.5 or newer. OpenCV 5 builds include the geometry module explicitly
  for drawing contour simplification.
- The current desktop development history is integrated into `master`, and
  new-machine setup uses the default clone without a feature-branch override.
- Live-follow latency tests respect the existing firmware minimum correction
  length and verify stable settling; exact fixed-path checks remain unchanged.

### Added

- Standalone Python mouse controller sources, simulator tests, packaging tools,
  and integration documentation under `standalone/delta-mouse-control/`.

## [2.0.0] - 2026-09-26

### Added

- Apache-2.0 first-party license, NOTICE, DCO 1.1 contribution certification,
  and explicit third-party redistribution boundaries.
- Device command broker and cell supervisor for serialized commands, controlled
  stops, fault state, and operator reset.
- G-Script analyzer/editor support, realtime tracking telemetry, external DXV1
  vision protocol, industrial camera optional-runtime handling, and calibration
  tests/documentation.
- Unified test runner, shared OpenCV qmake configuration, contributor guidance,
  repository style files, and GitHub collaboration templates.
- CMake build/presets alongside the legacy qmake build.
- Optional industrial-camera CMake target with external Pylon/MVS SDK discovery.
- Central application version and versioned plugin compatibility metadata.
- Reviewed legacy binary allowlist that prevents unreviewed artifacts entering CI.
- Audited Windows portable-package workflow with build metadata, SHA-256
  manifests, legal notices, and explicit vendor-runtime licensing gates.
- Checksum-pinned OpenCV/Qt license installers, Windows CI, dependency-isolated
  test builds, and a governed tag-to-release workflow.
- English-only repository validation covering tracked source, documentation,
  filenames, and visible DOCX content.
- Plugin API v3 with permission-checked host services, explicit lifecycle,
  dynamic G-Script primitives, namespaced plugin devices, versioned services,
  bounded events, tracking/vision access, permission UI, and a buildable
  reference inspection plugin.
- Native offline Block Programming plugin with structured drag-and-drop blocks,
  versioned project files, G-Script generation and validation, starter vision
  and multi-robot pick templates, and supervised worker load/run/stop controls.
- Adaptive mouse robot control with continuous relative Windows input, XY and Z
  scaling, bounded velocity prediction, time-based G-code segmentation,
  just-in-time command refill, braking, and reusable ordered-path planning.

### Changed

- Network servers bind to loopback by default and legacy remote execution is
  disabled by default.
- Manual, tracking, and G-Script device paths are routed through the command
  broker.
- Runtime logs, IDE state, unverified models, generated plugins and vendor SDK
  snapshots are excluded from version control and release packages.
- The incomplete vendored OpenCV 4.0 header snapshot is replaced by a
  checksum-pinned external OpenCV 4.11 dependency with its Apache-2.0 notice in
  release artifacts.
- Image filtering now uses an independently tested worker with guarded
  configuration loading and UI-thread result delivery.
- Virtual encoders, their timers, and tracking state now share one worker-thread
  ownership contract; UI updates are delivered by queued signals instead of
  cross-thread timer polling.
- G-Script metadata access and the application-wide running-worker count are
  synchronized for concurrent script threads.
- Device connection, encoder, and conveyor status are exposed as thread-safe
  snapshots; querying a disconnected device no longer creates a serial port on
  the caller thread.
- English is now the canonical language for UI messages, source comments,
  examples, help resources, commissioning documentation, and release artifacts.

### Security

- Manual/remote motion is blocked while the cell is in AUTO.
- Device timeout cancels the device queue and faults the cell instead of sending
  the next command into an uncertain response stream.

## Release history

- 2.0.0 is the first governed public-release candidate.
