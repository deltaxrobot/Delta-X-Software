# Getting started

To try a complete job, choose **Feeder → Tray** under **Examples** in Operate.
Follow Camera, Tool and Tray, then select **Use simulation measurements** in
Calibrate. On Run, choose **Create program** and **Run simulation**. Watch the
six parts fill the tray. Choose **Reset scene** for another batch or **Open
Operate** to see the saved job.

To commission a Delta X 2 with an upstream camera and an encoderless belt, follow the illustrated [conveyor tutorial](delta-x2-conveyor-tutorial.md).

## 1. Create or import a cell

Operate is the daily run screen. Choose **New cell** to create a setup, or **Import**
to open a `.dxcell` supplied by your integrator. Import creates a separate cell and
disarms generated live automation. Devices remain disconnected on launch unless you opt in for each one. Jobs always require a separate start.

**Setup** contains engineering tools. Cell names can be changed by double-clicking
their tabs. The Open menu also reopens a previously closed cell. Save stores your
workspace; its menu exports the selected cell with its programs and camera assets.

## 2. Connect and check devices

Use **Devices** to verify robot, conveyor and encoder addresses, baudrates and IDs.
Connect each required device explicitly and check its reported position/state.
To reopen a device automatically, connect it once and enable **Connect on startup**
above the device tabs. The setting follows the selected device in the selected cell.
On the next launch, Delta X opens the saved address using its saved baud rate.
An unavailable address stays offline and the reason appears in the log. Startup
does not scan for replacement devices, send Home, start jobs or acknowledge Recovery.
Imported cells require a new opt-in on this computer.

Robot **Auto scan** tries the last verified adapter first and searches for up to
4 seconds. During an attempt, **Connect** becomes **Cancel**; cancellation interrupts
discovery and returns the button to Connect after the worker closes its port.
Every robot connection attempt has a 6-second UI deadline. Failure reasons appear
in the button tooltip and application log; check power, the cable, baudrate and
whether another application owns the serial port before retrying.
**Training** uses simulated devices and cannot connect physical hardware. Close
Training and launch the regular application without `--training` for a real cell.
Home and verify the robot before a live job. W/U/V denote individual joint angles.
**Robot → Limits** optionally checks each commanded X/Y/Z (mm) and W/U/V joint
angle (degrees) against measured min/max bounds. Apply only while Ready and idle;
limits are saved with the cell. Use **G90** in that dialog and wait for confirmation
before manual axis moves. Mouse Control and generated automation send G90 themselves.
Reconnect, homing and a controlled stop clear the confirmation. Limits changes invalidate
existing measured calibration bindings, so regenerate commissioned automation afterward.

The guard checks explicit absolute linear move words, not robot kinematics, collision
clearance, omitted axes or braking trajectories. Homing remains under firmware control.
While enabled it rejects relative moves, arcs, velocity jogging and driver SYNC; conveyor
interception that uses SYNC therefore requires a separate commissioned controller limit
solution. No default operating envelope is invented for an unconfigured robot.

The software Ready badge is an execution state, not proof of hardware readiness.

## 3. Configure cameras and workflow

**Cameras** opens **Devices → Cameras**. Choose **Open webcam**, select webcams
by name and press **Start selected**. Each device card has **Start / Stop**,
**Setup** and **View**. **View** opens the camera in Object Detector. Verify the live preview, detector, object labels,
world mapping and tracking. A started camera is not proof of valid frames or detections.
Use **?** in the camera grid for the [Object Detector guide and practice image](multi-camera-vision.md).

In the camera card's **…** menu, enable **Start on startup** to open its saved
source on the next launch. A started USB webcam reconnects to the same card when
macOS detects the same device again. Press **Stop** to cancel a pending reconnect.

Use **Replace camera** on an offline card or in its **…** menu to select a different
webcam. The card keeps its camera ID and detector settings. Recheck lens and
coordinate calibration before running a job with the new webcam.

**Workflow / calibration** opens Automation Setup. Select a workflow and devices,
measure calibration and independent check points, and create the required programs.
Begin in Logic preview. Preview behavior belongs to the generated programs; Operate
does not convert arbitrary device commands into simulated commands.

## 4. Review and save programs

Use **Programs**, or double-click a program in Operate, to inspect its source.
Use **Create…** for templates or setup flows. **Files** opens the program explorer;
on a narrow workspace it collapses the device panel to make room. Switching
programs retains drafts. The left-side **Save** captures all programs in the workspace.
Save edits before running from Operate. Select all companion workers required by
one job, such as vision and robot workers. Every selected program is validated before
any starts. Generated live programs must pass their calibration and configuration seal.

Use **Save job** to name a worker selection. Saved jobs belong to their cell and can
be selected from the Job menu for the next product or operation. Changing worker checkboxes
switches the selection to Custom selection. Changed source or selected default devices
requires reviewing and saving the job again. Remove deletes a job preset while retaining its programs.

### Tune a running belt test

In **Setup → Program**, select the running **Belt speed test**. Once the robot reaches A, edit **A → B** and **B → A** in mm/s and press **Apply**. **Queued** means both feeds take effect together on the next departure from A. Live changes last for this run. Edit the program defaults to reuse the speeds after restarting.

Choose **Stop at A** to finish the current stroke and return. The program checks the controller’s XYZ position within 0.5 mm per axis before completing. Once the cell shows **Ready**, edit the program and press **Run**. Use **Stop cell** for an immediate interruption. A device error or an unverified return still requires Recovery.

## 5. Run, stop and restart

Select a cell and the job's program checkboxes, then press **Start job**. Watch the
worker statuses and camera preview. Operate preserves program filenames and sources.

**Stop cell** stops all workers and actuators in the selected cell. **Stop all** stops
all open cells. F8 stops the focused cell in Setup and its dialogs, or the selected
cell in Operate, Help, and Settings. Detector video stepping uses Ctrl+Right. These are software
controlled stops; use the machine's hardware emergency stop when required.

After a stop or fault, verify the machine, gripper and object state. Only then use
**Acknowledge stop / fault**. This permits a fresh run from the program's entry;
it does not resume the interrupted physical transfer.

## When something needs attention

- **Save the program**: go to Programs and save the editor changes before Start.
- **Calibration changed**: recheck measurements and regenerate the live program in
  Workflow / calibration. Imported live programs need review in their new cell.
- **Waiting for device**: check the relevant connection, firmware response and timeout.
- **Waiting for condition**: check the expected input, detection or handshake variable.
- **Needs attention**: read the cell fault, inspect Setup → Program → Diagnostics,
  correct the cause, then acknowledge after checking the actual machine state.
- **No detections**: inspect the camera preview, source, ROI, algorithms, model/labels
  and working-height world mapping. A camera session may be started without valid frames.

## Help and support

Help contains offline guides with search. **Export diagnostics** creates a JSON file
with software/Qt/system versions, cell states, worker names and queue/camera counts.
It excludes program source, arbitrary variables, device addresses and raw logs.
No data is uploaded. Send the file to your integrator using your usual support channel.

The Operate camera metric counts fresh, valid detector results rather than started
sessions. Its tooltip gives each camera's state and reason. **Needs setup** and the
Start tooltip show the same program/selection/editor/calibration checks used when
starting the entire job; those checks update after edits and binding changes.
A cold camera can still be started by the program. Device/encoder readiness is
checked at execution; the badge does not certify machine interlocks or physical
home state. Diagnostics include camera readiness/age without raw error paths.

## Interrupted operations and production history

**Recovery** appears when a run with physical command intent or a held tool/resource
is interrupted. The checkpoint is separate from settings and cell packages. Reopening
that cell requires reviewing the recorded worker, tool, cycle, UID and evidence.
Choose a verified outcome for every row, enter an operator name and a note, and confirm
grippers, objects/shared resources and machine readiness. Acknowledge alone cannot
clear pending operations. **Manual recovery** opens device controls with automation
blocked; mouse streaming remains disabled in recovery mode. Return to Recovery when
manual corrections are complete. No recovery action itself issues a robot/tool command.

After reconciliation a fresh program starts at its entry. Arrange the trays, input
objects and machine state for that entry; saved rows do not restore script indices.
Sensor evidence and timed evidence have different strength, and neither determines
the current physical state after a restart. Damaged checkpoints require explicit
archiving after checking the full cell; a copy is retained. Storage errors stop command
dispatch. Repair storage and reopen the cell before reconciliation.

**Production** shows sensor-confirmed placements, timed placements, process paths,
interrupted runs and the most recent 128 recorded outcomes. CSV/JSON export includes
object IDs, source checksums and operator notes; it is a production report rather than
a privacy-filtered diagnostic export. Simulation adds no physical production count.
Named resource locks coordinate cooperating G-Script workers inside one cell; every
worker must follow the same resource-name convention. They do not fuse camera IDs or
calculate robot collisions.


## Save and restore

**Save** writes all open cells immediately. Autosave also works during a running
program; saving does not change its current execution. Check the compact status in
the bottom bar: **Unsaved**, **Saving**, **Saved**, or **Save failed**. When a write
fails, the cell and application remain open so you can repair storage and retry.

**Save → History** lists up to 20 previous workspace versions. Stop operations and
resolve Recovery first. Restore replaces the open cells, programs and configuration;
confirm only after reviewing the selected date. The previous disk version is retained.
History keeps model/template/media paths; it does not copy these external assets.
Use **Export cell** for a portable `.dxcell` package.

**Settings → Backup / Restore** handles application preferences only. It does not
replace project data, even with an older mixed settings backup. Automatic preference
versions are listed in the folder opened by Restore. Workspace history never restores
physical checkpoints or resumes robot commands.


## Build a robot simulation

1. From **Operate**, choose **Build simulation**. Drag **Delta X 2**, **Conveyor**, and **Camera** onto the plan. **Add device** also works with the keyboard. **Starter layout** places all three with overlapping camera and robot coverage. Select the robot and choose its model. Add **Encoder** to measure belt travel.
2. The builder opens in **3D**. Drag a device to move it. Drag the background or right-drag to orbit, scroll to zoom, and choose **Fit** to frame the cell. **Top** gives a straight-down view for precise XY placement. Select a device to edit its centre in millimetres and its yaw in degrees. The conveyor arrows show positive travel. Set its length, width and **Pick Z** in the robot frame. The camera projects its field of view onto the pick plane. **Height** sets the lens height above that plane. **View width** sets the width covered at that plane. The encoder attaches to the belt, moves with it and reports signed travel rounded to its resolution.
3. Choose **Create simulation**. **Layout** shows the robot tool, belt and parts as they move. In **Devices**, connect **robot0** and **conveyor0** in their respective tabs. Connect **encoder0** if fitted. Use **Home**, jog and conveyor speed controls as on a physical cell.
4. Open **Camera** and start **Camera 1**. In **Camera setup → Coordinates**, calibrate to **robot0** on the pick plane. The blue cross shows the projected tool centre when the robot is connected. With the belt stopped and the virtual tool at **Pick Z**, jog to four spread-out locations, use **Pick point** and **Read robot XY** for each, calculate the mapping, then use **Test point** on a fifth location. Apply it.
5. In **Program**, use the same G-Script worker and device IDs as for hardware. **D0** operates the gripper. The starter layout uses a contact height of −280 mm. For tracking on a moving belt, configure the encoder and tracking in the normal workflow. Commands, detections and tracks use the same interfaces as in a physical cell.
6. To commission, choose **Layout → Create hardware copy…** in the regular desktop app. The new cell has its own device bindings, the same program sources and the same detector IDs. In **Camera setup → Source**, bind the existing **Camera 1** to the physical webcam. Connect the real devices, measure the real camera mapping and encoder scale, and review or regenerate calibrated programs before **Start job**.

The editor supports one device of each type in this version. The 3D view follows all three robot axes, belt travel and individual parts. A lifted part follows the gripper. On release it falls onto the moving belt or the floor 60 mm below it. The overhead camera also accounts for height when projecting the tool and parts. The arm geometry is illustrative. The 3D tool follows the selected firmware timing profile in XYZ and W. The virtual robot envelope is a 160 mm radius and Z from −330 to −200 mm. Mechanical lag, arm collisions, lens distortion and grip force require physical verification. A saved layout reopens with fresh parts and devices disconnected.

## Pick a moving part with W rotation

In **Operate → Examples → Moving pick · W**, connect **robot0**, **conveyor0** and **encoder0** under **Devices**. Start **Camera 1** under **Camera**. Under **Program**, run **Moving pick**, then open **Layout**. The example supplies a calibrated virtual camera and starts the belt at 35 mm/s. The tool turns to 45° during the intercept, closes at −280 mm, and lifts the part to −238 mm while turning to 90°. The belt continues to run. The supplied cell uses Delta X S V6. To try another robot after a pick, stop the camera, stop the belt, release the part with **M05 D0**, then choose **Layout → Edit layout**, select the robot, and change **Model**. Restart the devices and camera. When commissioning a hardware copy, replace the simulated grip check with the gripper's feedback input. [Firmware profiles and assumptions](robot-motion-timing.md)

## Camera pickup from a vibratory feeder

In **Operate**, choose **Feeder → Tray** under **Examples**. This creates a separate virtual cell;
its name includes **Simulation**. To resume it, select that cell and open
**Workflow / calibration**. Real cells have **Feeder → Tray** in Program.
Use **Detector…** for camera details, then **Workflow…** in the workspace tab bar
to return to the same guided step. Unfinished measurement tables stay in the
dialog; camera names and settings refresh on return. **Point tools** contains
manual transform utilities; **Workflow calibration…** opens measured recipe setup.

1. **Camera**: check the live image and tracked IDs. Choose a camera; use
   **Pickup region…** for the robot-coordinate region and detector algorithm.
   **Detector…** opens camera sources, image processing, templates, YOLO and
   tracking. Use **Workflow…** to return to the same step with measurement drafts retained.
2. **Tool**: choose the robot, separate gripper/feeder output channels, feedback,
   pulse/settle time, contact heights and Safe Z. In the virtual scene, robot0,
   D0, D1 and Sim.Grip are fixed. Hardware values remain configurable.
3. **Tray**: set rows, columns, pitch, first pocket and part count. The preview
   numbers pockets in placement order. Capacity and virtual workspace errors
   block the next step.
4. **Calibrate**: teach references, enter separate Check measurements, Solve and
   Apply each item, including feeder I/O. **Use simulation measurements** is
   available only in a virtual cell. Changing relevant geometry or configuration
   invalidates affected checks. Virtual measurements cannot commission hardware.
5. **Run**: **Create program** saves the recipe, calibrated G-Script and an
   Operate job named **Feeder → Tray**. Recreating the same intact generated
   program updates its worker; edited programs are preserved. **G-Script**
   expands the source. Virtual cells have **Run simulation** and a live scene;
   hardware jobs run from Operate after normal readiness checks.

A stationary vision pickup searches with bounded retries. If no eligible part
is found, it pulses the feeder, stops it, waits for settling, and searches again.
It reserves an object UID, refreshes its position before contact, confirms grip
when feedback is configured, retracts, places in the next pocket and confirms
release. A full or partly filled virtual tray requires **Reset scene** before a
new batch. Completion and saved state are displayed next to the placement count.

Open **Test faults** to try **Miss next grip**, **Empty feeder**, **Jam feeder** or **Camera offline**.
A failed search stops after its retry limit. **Stop** cancels the program and
switches off its configured feeder auxiliary output, retaining gripper state and
motor hold. **Recover scene** asks before clearing an interrupted virtual cycle,
resets virtual objects and records an operator reconciliation. Hardware Recovery
still requires inspecting actual objects and I/O. A controlled software stop is
not a hardware emergency stop; controller handling of an in-flight move must be
verified on the actual cell.

The scene processes generated camera pixels through the normal Object Detector,
tracker, G-Script runtime, command broker and checkpoint store. Simulation outcomes
are counted separately from physical production. It models a planar tray and
three-axis robot with travel/contact/output checks, not robot dynamics, inverse
kinematics, full collision geometry, realistic part agitation or real camera
lighting. Test those on the actual cell before commissioning.

Launching the executable with **--training** uses a separate training storage
profile, blocks physical device command routes, and does not open the normal CLI
control endpoint. Saved virtual recipes/programs survive reopening; the virtual
scene starts fresh, while unresolved checkpoint recovery remains mandatory.

## Moving cakes into indexed boxes

Use **Operate → Examples → Conveyor → Box** for the two-belt simulation. Configure Camera → Devices → Box → Calibrate → Run. The cake belt runs throughout production; the box belt stops for filling and requires a clear sensor before accepting another box. The default job fills three boxes with six cakes each. Reset scene prepares another batch; Recover scene reconciles an interrupted virtual cycle. See [conveyor-box-validation.md](conveyor-box-validation.md) for physical setup requirements and fault tests.

### Two-robot spoon line

For one source camera, two moving belts and two encoders, follow the [spoon packing guide](spoon-two-belts-operator-guide.md). The starter opens in Logic preview without calibration evidence. Run phase/belt-control programs separately from the two production workers.

## Custom workflows

**Program → Create → Workflow Composer…** composes calibrated operations with conditions, signal waits, bounded loops, I/O, detector snapshots, resource blocks and reusable procedures. Each worker becomes a G-Script program. A Controller worker runs logic/I/O without robot motion. Templates remain reusable operations; they do not constrain the workflow graph. See [Workflow Composer](workflow-composer.md) for setup, preview, calibration, storage and Stop behavior.

## External applications

Open **Setup → Socket** to configure TCP access and open the English integration guide. Use the [Socket API](socket-api.md) for cell telemetry, External variables, G-Script management, device commands and Object Detector ownership. Phone control remains under Web Control.

Custom vision applications: configure **Detect → External** on each camera, then use **Connection / Test / Guide**. See [External detectors](external-detector.md) for app-image and own-camera integration through the authenticated socket.
