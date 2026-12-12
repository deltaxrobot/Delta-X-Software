# Hardware checks

The test suites use the simulator and fake devices. They cannot show that a
real controller answers the way the software expects. Run these checks on a
real cell before a release, and after any change to device control, robot
recovery, Mouse Control, the device pages or Vision.

Each check lists what to do, what you should see, and what to record. A check
passes only when everything under **Expect** happens. Write down what you saw
when it does not, and stop: do not work around a failed check on a live cell.

## Before you start

- One operator runs the checks. The E-stop is within reach and has been tested.
  A software **Stop** is not a safety function.
- The cell is clear of people, parts and loose tools. The robot's reach has no
  fixtures above the Z you will use.
- Note the commit or build number, the operating system, each robot's model
  and firmware version (`FirmwareVersion`), and each conveyor's type.
- Use low speeds: 50 mm/s or less for robot moves, 30 mm/s or less for belts.
- Use a project made for testing, not a production project.
- Keep the **Log** visible. Most checks ask you to read the commands sent and
  the replies received.

Record each check as **Pass**, **Fail** or **Not run**:

| # | Check | Hardware | Result | Notes |
| --- | --- | --- | --- | --- |
| 1 | Robot resync | Delta X 2 | | |
| 1 | Robot resync | Delta X 3 | | |
| 2 | Mouse Control | Delta X 2 | | |
| 2 | Mouse Control | Delta X 3 | | |
| 3 | Device pages | Each connected device | | |
| 4 | X Encoder through its X Conveyor | X Conveyor board | | |
| 5 | X Conveyor mode 3 | X Conveyor, Desktop Conveyor | | |
| 6 | X Encoder button mode | X Conveyor board | | |
| 7 | Vision with a robot | Camera, robot | | |

In **External Device**, the receive view displays the first reply and samples
later replies at most twice a second per project, including across midnight.

If the Log shows **Device reply exceeds 64 KiB**, the device connection closed
after receiving more than 65,536 bytes without a line feed. Verify the selected
port, baud rate and controller protocol before reconnecting. Reconnecting a
Delta X 2 resets the controller and loses its position.

## 1. Robot resync after a stop, a timeout or an interrupted query

After a stop, a timeout or an interrupted query, the software asks the robot
`DeltaState` and accepts commands again once the robot answers `Free`. It must
not reconnect: reopening the port resets a Delta X 2 and loses its position.
Run this check on each robot model you ship.

**Stop during a move**

1. Connect the robot and press **Homing**.
2. In **Program**, run a G-Script with a slow move of about 80 mm. Change the
   points so they are safe in your cell:

   ```
   robot0 G01 X0 Y0 Z-300 F50
   robot0 G01 X80 F10
   ```

3. Press **Stop** (the **Run** button while a program runs) during the second
   move.

**Expect:** the robot halts. Within about a second the Log shows `DeltaState`
sent and `Free` received. No **Reconnect robot** or **Recover robot** button
appears. **Read current robot position** shows where the tool really
is. The robot was not reset: it did not lose its position or re-home by itself.

5. Press **Homing**, then jog one step in X to confirm the robot takes commands.
   Put `F50` on the next move, because the firmware keeps the last feed.

**A move longer than its timeout**

1. Run a G-Script whose move takes at least 30 s, for example
   `robot0 G01 X60 F2` from a safe point.
2. Wait for it to finish. Do not press anything.

**Expect:** the move runs to the end and ends with `Ok`. While it runs, the
Log shows `DeltaState` asked and a busy answer. The program and the cell do
not fault.

**An interrupted query**

1. Run a G-Script that reads the position in a loop, for example:

   ```
   WHILE 1
       robot0 Position
   ENDWHILE
   ```

2. Press **Stop** in **Program** after a few seconds.

**Expect:** the program stops. The robot resyncs as above and accepts a jog
without a reconnect. A late reply is not taken for the answer to the next
command: the next **Read current robot position** matches the tool.

**If it fails:** record the last 30 Log lines. If the robot stays locked, use
**Recover robot**, then **Homing** before any other move.

## 2. Mouse Control

The built-in reach of Delta X 2 (radius 160 mm, Z −450 to −235) and
Delta X 3 (radius 170 mm, Z −518 to −300) comes from the firmware, not from a
measurement. See [Mouse control](mouse-robot-control.md).

1. Home the robot. Open **Manual control → Mouse**. Under **Settings**, set
   **Z floor** at least 20 mm above the table and the highest fixture, and
   **Speed** to 50 mm/s.

**Expect:** the dot on the map matches the tool's X and Y. Opening the panel
sends only `PositionOffset` and `Position`.

2. **Follow:** hold the left button near the dot and move the pointer slowly.
   Release.

**Expect:** the tool follows the pointer and stops when you release. Moving
the pointer outside the circle stops the tool at the edge, and the status says
so. **Esc** stops the tool at once.

3. Hold the Z bar and drag down toward the red Z floor.

**Expect:** only Z moves, and the tool stops at the Z floor.

4. **Place:** click a point on the map. Nothing moves. Press **Go**.

**Expect:** the tool moves to the target and stops. While it moves, **Go**
reads **Stop**, and pressing it halts the tool.

5. Find the edge of the reach: in Place mode, set targets on the circle at
   0°, 90°, 180° and 270°, at the highest and lowest Z the reach allows above
   the Z floor. Press **Go** for each.

**Expect:** every target is reached without `DesiredPoint is outside the
moving area!` in the Log. If the firmware rejects a point the map allows,
record the point and the model: the built-in reach is too large.

6. Set **Map rotation** to 90° and stand where the map now matches.

**Expect:** moving the pointer right moves the tool to your right.

## 3. Device pages

Each device page has its own form now. Check that every control still works.

**Robot**

1. Connect with **Auto** checked, then disconnect and connect again with a
   chosen **COM** port. (A reconnect resets a Delta X 2; press **Homing** after
   it.)
2. Jog each axis one step with the buttons and with the Shift shortcuts shown
   on them.
3. Type a value in a position field while the robot moves.

**Expect:** each jog moves the axis shown, and its direction matches the
label. The field you are typing in keeps your text; the other fields update.
**Motor hold** releases and holds the motors. Outputs D0–D7 and the
**Vacuum**, **Grip** and **Laser** controls switch the end effector.

**Conveyor**

1. Connect a conveyor. Apply **Velocity Control**, then hold **Forward** and
   **Backward**.
2. Enter a command in a custom field, for example `conveyor0 M311 20`, and
   click its button, then press Return in the field.

**Expect:** the belt runs while the button is held and stops on release.
Each custom command is sent once per click or Return.

**Encoder:** connect, press **Read**, move the belt by hand or at low speed,
and press **Read** again. **Expect:** the position changes by about the
distance moved. **Reset** sets it to 0.

**Slider:** connect, press **Home**, move to two positions, then press
**Disable motors**. **Expect:** the slider reaches each position and the
motors release.

**External device:** connect, send a line with **Transmit to MCU**. **Expect:**
the line arrives at the device, and its replies show in the received area.

## 4. X Encoder through its X Conveyor

The X Conveyor and the X Encoder are one board, so one connection serves both.

1. On **Conveyor**, choose **X Conveyor**. Do not connect it yet.
2. On **Encoder**, choose **X Encoder**, check **Link to X Conveyor** and select
   the same conveyor.
3. Click **Connect** on the Encoder page.

**Expect:** the conveyor connects, once. The Encoder page shows
`Via conveyorN`, and the Conveyor page shows the conveyor connected.

4. Press **Read** on the Encoder page, run the belt at 20 mm/s for a few
   seconds, stop it and press **Read** again. Press **Reset**.

**Expect:** the Log shows `M317` sent to the conveyor and a `P0:` reply. The
position grows by about the distance the belt ran, and **Reset** sets it to 0.

5. Click **Disconnect** on the Encoder page. Uncheck **Link to X Conveyor**.

**Expect:** the conveyor disconnects, and the label no longer reads
`Via conveyorN`.

## 5. X Conveyor mode 3

On X Conveyor firmware 2.1.1, `M310 3` is **Input Control**: the controller's
input pins (`M332`) and the encoder buttons (`M316 3`) drive the belt. On a
Desktop Conveyor the same mode is **Potentiometer**.

1. Connect an X Conveyor. Choose **Input Control** and click **Apply Mode**.

**Expect:** the Log shows `M310 3` and `Ok`. The mode list shows **Input
Control**, and the speed and position controls are hidden. The configured
inputs or buttons drive the belt.

2. Choose **Velocity Control** and click **Apply Mode** before going on.
3. If you have a Desktop Conveyor, connect it.

**Expect:** the first mode is called **Potentiometer**, and the knob drives the
belt in that mode. **Output Control** cannot be chosen.

## 6. X Encoder button mode

The software assumes the `M:` field of the `M318` answer is the `M316` mode.
This check confirms it.

1. Connect the X Conveyor board. In the terminal, send `conveyor0 M316 3`.
2. Send `conveyor0 M318`.

**Expect:** the answer starts with `M:3`, for example
`M:3 C:2 S:10.24 R:1 T:500`, and appears in the Log without a timeout. Record
the full answer.

3. Send `conveyor0 M316 0` to return to absolute reporting, which tracking
   needs. Send `conveyor0 M318` again.

**Expect:** the answer starts with `M:0`.

## 7. Vision with a robot connected

1. Connect a camera with no saved **Target rate** and open **Vision**.

**Expect:** the live image runs at about 10 FPS.

2. Sample a Blob tool, then change the image size: choose another camera or
   change **Resize** or **Crop**.

**Expect:** the **Parts** step names the tool and both image sizes and asks you
to sample it again. The **Image** step does not show **Camera issue**. Sample
the tool again.

3. With the robot connected and homed, run **Calibrate XY…** as in
   [Camera-to-robot mapping](point-tool-calibration.md#camera-to-robot-mapping).
   Use **Check point** on a mark not used for the mapping.

**Expect:** **Record XY** reads the robot's position and moves nothing. The
check error is within the tolerance your cell needs. **Read XY** on three more
marks gives positions within the same tolerance.

## After the checks

Return each device to a safe state: belts stopped, robots homed with the motors
held or released as your cell requires, encoders in `M316 0`. Attach the filled
table and any Log excerpts to the pull request or release.
