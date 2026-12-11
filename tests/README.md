# Test suite

Run the complete suite from the repository root:

```powershell
python tools/run-tests.py
```

The runner locates Qt/MSVC, creates out-of-source builds under `build-tests/`,
executes every QtTest binary, then runs the DXV2 Python protocol tests. Use
`python tools/run-tests.py --help` for filtering and CI options.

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

The `plugin_contract` suite validates the versioned SDK metadata independently
of any vendor camera runtime.

The `gscript_formatter` suite covers the editor's **Format code** command:
numbering, the lines that stay without a number, whitespace, the size limits
and `GOTO` retargeting. It formats every bundled example and checks that each
`GOTO` still lands on the same statement and that the analyzer still accepts
the program.

The `gscript_functions` suite covers the functions a G-Script expression can
call: the math functions in degrees, the argument counts, and the
`#cloudPoint...` functions, which add, read, update and remove calibration
points, save the mapping to the project variable after each change, keep one
mapping per project, export and import named copies and transform through the
mapping.

The `lens_calibration` suite renders chessboards seen by an ideal camera. It
checks which views the lens calibration keeps (whole board, any channel layout,
not too close to a view already kept), that the dialog locks the board size
once views are kept, and that eight views solve the focal length and reach the
caller. A camera change before **Calculate and apply** closes the dialog
without applying.

The `detector_tools_dialog` suite drives the **Detector Tools** editor with a
fake camera and a drawn scene: it waits for the image it asked for and ignores
others, gives up after the capture timeout, adds a tool, samples a red disc,
tests the tools (two discs found), and checks which method needs which fields,
that removed IDs are not reused, that a pick ROI that cannot be mapped blocks
saving, and that everything is disabled once the camera is no longer the one
the editor opened for.

The `xy_calibration_editor` suite drives the **Calibrate XY** editor with a
fake camera, robot and scene: it waits for the image it asked for, gives up
when the input changes or no image comes, needs four pairs for the planar
mapping and two for the similarity, saves the points and the check mark,
brings saved points back on the first frame, reads the robot position only into
the point that was selected when the read was sent, and keeps the editor open
when the scene refuses the mapping. Reading the position never moves the robot.

The `program_find_bar` suite drives the **Find** bar of the program editor:
a one-line selection becomes the query, Return and Next search forward,
Previous searches backward, both wrap around the program, a missing text says
"No match" until the query changes, and Escape or Close gives the focus back to
the editor.

The `gscript_expression` suite covers the G-Script expression evaluator on its
own: operator precedence and associativity, word operators that need spaces,
string literals that keep operators inside, `OR`/`AND` that skip an unreachable
right-hand side, names and calls handed to the resolver, and the exact error for
each malformed or non-finite expression.

The `gscript_program_index` suite covers the scan that finds FUNCTION blocks
and LABEL lines before a program runs: names in upper case without `#`,
parameters, the matching ENDFUNCTION, comments, blank lines and line numbers
such as `N40 LABEL end`.

The `external_vision_process` suite starts a small Python script in place of an
external vision detector. It checks the arguments and environment the detector
receives (project, image source, model path, object size, `PYTHONPATH`), that
that its output and exit are reported, that **Stop** ends it and reports the
stop as requested, that a Python that cannot start is reported, and that
closing the window waits for it without reporting. It needs `python3` on
`PATH` and skips otherwise.

The `gscript_templates` suite checks the G-Script template dialog: only the
chosen template's fields can be edited, each template carries its options and
the chosen detector into the program, and every generated program passes the
G-Script analyzer.

The `position_variable` suite checks how a saved position becomes a
`#Name = (x, y, z)` line: name clean-up, reading a stored point, replacing only
the declaration with exactly the same name (also behind a line number), adding
a new one below the others, and the dialog's **Use current**, **Load** and **Save** buttons.

The `plugin_host_bridge` suite checks what the application gives plugins: the
plugin settings (enabled, disabled, permissions, search folders), project
variables, device commands sent through the broker as plugin commands,
detection frames, claiming and completing tracked objects, health and telemetry
variables, a controlled stop that faults the cell, and plugin log lines.

The `phone_control_dialog` suite drives the **Phone control** dialog with a
fake web server: no network, pairing with a QR and **Copy link**, a pairing
that cannot start, a redeemed link, the remembered network, the paired device
list with **Disconnect**, **Turn off access** and **Open on this computer**.

The `block_programming` suite verifies the block catalog, templates, nested
document round trips, input bounds, structural/process diagnostics, and that
generated templates pass the real G-Script analyzer.

The `plugin_manager` suite builds real API v2 and v3 libraries. It verifies
backward-compatible discovery, permissions, lifecycle, G-Script/device/service
registration, events, commands, project-scoped settings, disabled IDs,
duplicate rejection, missing directories, reverse cleanup, and unload on every
supported operating system. It also loads the bundled Block Programming plugin,
creates its native panel, and exercises its catalog/template/compile commands.
It checks that **Settings > Plugins** shows the manager of the project it is
given, keeps that view while the same project stays selected, and drops it when
the project's manager is destroyed. `cli_integration` switches between two
projects in the main window and checks that the Modules tabs carry no plugin
manager.
`gscript_runtime` also executes a dynamically
registered primitive and stores its result in a project variable.

The [G-Script command tour](../docs/gscript-command-tour.md) is executable test
data in `script-example/gscript-command-tour/`. `gscript_runtime` runs all 12
files with isolated variables, temporary mapping files and mocked asynchronous
hardware responses. It also checks example coverage against the registered
keywords, M98 targets and numeric-function dispatch table. `cli_integration`
runs the software-only language/math files through the real application bridge.

The industrial camera runtime test is executed when a built plugin is available.
Use `--require-industrial-plugin` in release validation when skipping it must fail.

`tests/tests.pro` is also provided for IDE discovery and aggregate qmake builds;
the Python runner remains the canonical build-and-test entry point.

## Settings and data stay out of the user's folders

Every suite's `.pro` includes `tests/common/test_isolation.pri`. Before `main()`
it turns on `QStandardPaths` test mode. When the application object starts, it
sets the organization to `DeltaXTests` and the application name to the suite's
executable, and makes `QSettings()` write INI files. `VariableManager`,
`SettingsManager` and every other settings or data path then resolve inside Qt's
test locations (`~/.qttest` on macOS and Linux), never the operator's
`settings.ini`. A test may change the names or paths for its own purpose; it
must not turn test mode off. `variable_manager` checks where the files land.

The runner records the user's real settings files and folders before and after
each suite: the application's `settings.ini`, `settings_backup.ini` and
`preferences.ini`, the older `DeltaRobotSoftware` folder without the
organization, and a folder named after any suite executable. It fails a suite
that changes them. If the Delta X application is running, it may save its own
settings during the run; close it and run the suite again.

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
feed rates, laser-off ordering, settings round-trips, panel geometry, and the
`DrawingPage` control names, defaults and button wiring.
These tests never connect to or move a robot.

## Device pages suite

`python tools/run-tests.py --test device_pages` builds the **Slider**,
**External device**, **Encoder**, **Conveyor** and **Robot** pages from their
own forms.
It checks the control names the device inventory looks up, the form margins,
that Return in the slider speed and position fields reports the text, that the
external device field sends its text and is then cleared, and that the receive view starts again
after 50 lines. The commands these fields send (`M320` to `M323` and the raw
external device text) are checked in `cli_integration` with a signal spy.
For the **Encoder** page it checks the names, the margins, which controls each
encoder type shows, and the velocity measured from two readings.
`cli_integration` checks that a type change and encoder readings in
`RobotWindow` reach the page. For the **Conveyor** page it checks the names,
the margins, that each custom start and stop button and field asks for its own
command, and the jog speed for each direction, including the 50 used for 0 and
the fields it refuses. The X conveyor test in `cli_integration` holds Forward
and sends a custom command to a fake controller. For the **Robot** page it
checks the names, the margins, that the position and motion readout fills each
field without sending, and that it leaves the field being typed in alone.
`ui_theme` builds the robot panel layout and jog controls on this form. No
device is connected.

## Geometry page suite

`python tools/run-tests.py --test geometry_page` builds the **Geometry** page
from `ui/GeometryPage.ui`. It checks the control names that the interpolated
mapping controller looks up, the form margins, and that the tracking manager
and interpolated mapping group boxes show and hide their frames.
`cli_integration` checks that **Calculate Scaled Vector** and **Solve
Similarity Transform** read and write the fields of this page, and that each
Save button is enabled only after its result was calculated.

## Vision page suite

`python tools/run-tests.py --test vision_page` builds the **Vision** page from
`ui/VisionPage.ui` with the real image viewer. It checks the names and margins
the form kept from `RobotWindow.ui`, that the five group boxes show and hide
their frames, the circle detector defaults for empty or invalid fields, the
size filter taken from a rectangle drawn on the image, and the image size and
zoom labels. `cli_integration` checks that `RobotWindow` still sends the size
filter and updates the image labels when the viewer reports a change.

## Program code page suite

`python tools/run-tests.py --test program_code_page` builds the code side of
the **Program** page from `ui/ProgramCodePage.ui` with the real code editor.
It checks the names other tests and the Web Control page look up, the form
margins, the program explorer (open a folder, go up one folder, stop at the
top, refresh the typed folder, do nothing before a model is set) and the
terminal panel, which appends at the end and starts again past 200 lines.
`cli_integration` checks that the explorer buttons and the device log in
`RobotWindow` reach this page.

## Worker thread shutdown suite

`python tools/run-tests.py --test worker_thread_shutdown` checks
`stopWorkerThread`, which `RobotWindow` uses to stop its worker threads when a
project window closes. The worker must be deleted on its own thread, a null or
threadless worker and a worker on the calling thread must be left alone, and
50 000 workers that delete themselves as their thread ends must stop without a
crash while every core is busy. That last case catches a second
`worker->thread()` read after `quit()` in about 19 runs out of 20.
