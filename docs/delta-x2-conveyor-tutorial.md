# Delta X 2 · From installation to the first aligned part

[Đọc hướng dẫn bằng tiếng Việt](delta-x2-conveyor-tutorial-vi.md)

A USB camera sees a part upstream. By the time the Delta X 2 can reach it, the part has left the image. In this tutorial the belt runs at a steady speed without an encoder. The robot turns joint W to the detected heading, picks the moving part and releases it into a fixed nest.

**To see the result first**, click **Run 3D simulation** in Operate (under **Examples** when a cell is already open). Watch the arrow in the camera inset, the rotating tool and the final **Part** angle. Choose **Stop after pick** to finish the transfer. This example already has virtual geometry. The steps below teach a new cell from measurements.

## 1. Install the cell

![Delta X 2 above the belt, with the upstream camera on the left and a fixed placement nest beside the belt](assets/oriented-conveyor/install.png)

1. Secure the robot base, belt and nest. Mount the suction tool so its cup can reach the pick surface and the nest. Provide a way to empty the nest between placements.
2. Aim the camera at the **incoming** belt. Put the entire part in view long enough to establish a track. Lock focus, exposure and the mount after setting the lighting. A diagonal belt and an oblique camera are both supported.
3. With the belt stopped, mark a fixed datum on the conveyor structure. Measure **+X along travel** and **+Y across the belt**. Define Z = 0 at the top of the parts where the cup makes contact. Carry this same datum into the robot's pickup area.
4. Verify clearance above the highest part, belt rails and nest. Check the mechanical stop and the gripper output before enabling automatic motion.

**Example geometry.** The level belt runs at 30° to robot X. The camera looks down at 24° from vertical. Belt yaw changes the XY direction. A physical change in elevation also requires measuring Z at the robot-side references.

![Plan showing separate camera and pickup areas, with four camera teach marks, three robot teach marks and independent check marks](assets/oriented-conveyor/reference-marks.png)

## 2. Connect devices and verify the detector

| In the software | What to do | What to look for |
|---|---|---|
| Operate → New cell → Devices | Select Delta X 2, connect, home with the work area clear, then request Position. Configure the actual vacuum output and its feedback if fitted. | X, Y, Z and W update after a small jog. The cup holds and releases a test part. |
| Devices → Encoder | Select **Virtual Encoder** for tracking source 0. Use the belt drive to start, stop and set speed. | The input tracking source exists. Its speed will come from measurement in step 5. |
| Devices → Cameras → Open webcam | Select the USB camera and **Start selected**. Use **Setup** to set the final resolution and apply any lens correction or crop before teaching points. | A live image of the correct belt. Moving a test part changes the image. |
| Object Detector | Enable **Blob**, **Angle** and tracking. For a part with a distinct broad end, choose **Angle direction → Wide end**. Adjust threshold and area in **Blob mask**, then return to **Overlay**. | One stable track per separated part. Turn a part through 180°. The arrow must follow the same physical end each time. |

![Live detector overlay with a tracked asymmetric part and an arrow marking its heading](assets/oriented-conveyor/detector.png)

A symmetric silhouette supplies an axis with two possible ends. If end-for-end orientation matters and the shape gives no direction, add a visible mark or use a detector that reports a directed heading. Keep **Pick point** at **Centre** for the example. If the real gripping surface is elsewhere, teach and verify the chosen contact point.

## 3. Create the one-robot recipe

Choose **Set up picking…** on the 3D layout, or open **Program → Create… → Conveyor pick and place…**. A fresh setup starts with one four-axis robot and an upstream camera. Keep **Logic preview** on and set **Cycles** to **1**.

1. In **Workers**, enable **Upstream camera**, **Align part direction** and **Distinguish head / handle**. Keep one row for robot 0 with four axes. In **Pickup**, choose the running camera, **Blob** and tracking source 0.
2. In **Worker fields → Pickup**, enter the reachable pickup rectangle in **robot XY**. **Pick lead (ms)** is the measured time from claiming a part to gripping it. Allow enough space for the part to remain in bounds during that interval.
3. In **Worker fields → Place**, enter the nest pose. Under **Tool**, enter the real output commands and feedback variable. For a tool without feedback, select timed grip and measure the settling delay.
4. Set **Queue travel** beyond the distance from detection to the far edge of the pick zone. Set **Queue age** beyond travel time at the slowest commissioned speed. Set **Identity tolerance** above measured tracking error and below half the minimum part spacing.

![Workers settings for one four-axis robot using an upstream camera and directed orientation](assets/oriented-conveyor/workers.png)

## 4. Teach the tool and the two coordinate maps

Open **Calibrate**. Choose tolerances from the part, cup and nest clearances. **Teach** fits a model. **Check** uses separate observations. Select **Solve**, inspect the maximum error, then **Apply**. Hover over a task for its measurement instructions.

| Select | Take these measurements |
|---|---|
| R0 · W | Hold the wrist XYZ fixed. Attach an off-axis marker and measure its XYZ at several W commands, including neutral. Reserve other angles for Check. |
| R0 · Tool 1 / R0 · I/O 1 | At several poses, record wrist XYZ/W and independently measured cup-tip XYZ. With a test part, verify both grip and release. |
| R0 · Place | With the nest clear, jog the cup to the intended contact point and orientation. Request Position, then **Capture**. Reapproach twice for Check. |

**Camera → conveyor.** Place four measured marks across the field at pickup height. Stop the belt. In **Calibrate → camera0 · Conveyor**, choose **Pick marks…**. Click a mark on the frozen image, enter its measured conveyor X/Y in millimetres and click **Add point**. After four marks, the tool asks for two independent check marks and then shows the result for review and **Apply**. A copied pixel belongs to its camera, cell and image dimensions.

![After clicking the third mark, enter its measured position on the belt and choose Add point.](assets/oriented-conveyor/pick-marks.png)

**Conveyor → robot.** Move to the robot pickup region. With the belt stopped, use at least three marks forming a triangle. Enter Conveyor X/Y/Z for each mark. Jog the calibrated cup tip to that mark, request Position, select the row and **Capture** its robot coordinates. Check two additional points. This transform accounts for the actual belt direction and height relative to the robot.

![Conveyor reference points paired with the robot TCP positions at those points](assets/oriented-conveyor/frame.png)

## 5. Measure belt speed, delay and orientation

1. **Input · Measured speed.** Time a moving mark between two fixed references at the intended drive setting. Enter elapsed **milliseconds** and signed travel **millimetres**. Use at least three Teach runs and two fresh Check runs. For example, 70 mm in 2,000 ms gives **35 mm/s**. Apply the result.
2. **input · Delay.** First verify the mapping with a stationary part. At several measured speeds, measure the distance the moving mark is ahead of its image-derived position along travel. Enter speed and signed error, then check at separate speeds. A 1.75 mm lead at 35 mm/s corresponds to 50 ms. Remeasure at the production speed after the delay test.
3. **R0 · Conveyor angle → W.** Record the detected **conveyor-frame angle**. Jog W until the gripper's chosen reference aligns with the same physical end of the part. Enter the pair, repeat for three headings and check two others. Include a head/handle reversal and check the reachable W range.
4. **R0 · Trial.** Use controlled test moves at both ends of the pickup zone and at the nest. Enter target and independently observed actual XYZ/W, with unused U/V set to zero. Verify pick contact, release and final part orientation at operating speed. Apply and save the recipe.

![Measured speed calibration showing elapsed milliseconds and signed travel](assets/oriented-conveyor/belt.png)

## 6. Generate, read and run the GScript

Open the **G-Script** tab. With **Logic preview** enabled, choose **Create preview program** and run it to check the sequence. For a motion run, reopen the same recipe, verify the calibration tasks, turn off **Logic preview**, then **Create motion program**. Select the newly generated robot worker in **Program** or **Operate**. The generated worker uses this sequence:

| During the cycle | What the GScript does |
|---|---|
| Observe | Starts the selected camera. Binds its conveyor tracking source, calibrated robot frame and downstream queue. |
| Claim | Waits for a confirmed part inside the pickup bounds. Checks confidence and directed angle. Reserves its UID so it can be picked once. |
| Intercept | Refreshes the same part, transforms its heading to W and uses belt velocity for the synchronized approach and contact moves. |
| Transfer | Switches the gripper on, checks feedback or waits the taught time, completes the claim and lifts. Moves to the taught nest pose and W, releases, then retracts. |

For a **physical run**, confirm the tool is empty and the nest is clear. Start the camera and run the belt steadily at its measured speed before feeding one part. This one-belt worker expects the belt drive to be running. Save the workspace, select only the motion worker and choose **Start job**. Watch one complete release before increasing **Cycles**. Change the recipe and regenerate when altering a commissioned program.

For the **continuous simulation**, choose **Operate → Examples → Random orientation · Align and place → Start picking**. Open **Layout → Program** to inspect or edit the example's first worker. Its GScript waits for a camera frame, claims a part, calls `visionMove` for approach and contact, then moves to the taught place W. **Start picking** runs that cell's first worker, including edits. The supplied loop supports **Stop after pick**. An edited program offers **Stop cell** during execution.

![A part on the fixed nest after release, with the live camera inset and placement angle](assets/oriented-conveyor/placed.png)

## If a pick misses

| Observation | Check first |
|---|---|
| Wrong position even with a stationary part | Check independent camera marks, contact height and the shared belt datum. Check the robot-side marks using the calibrated cup. |
| Stationary check passes, error grows farther downstream | Remeasure belt speed under load. A 2 mm/s error becomes 4 mm after two seconds. An upstream camera cannot observe downstream slip or an unreported stop. |
| Part appears in the image but never gets claimed | Verify tracking, directed angle, camera mapping target, robot bounds, queue age/travel and pick lead. Confirm positive belt travel moves toward the robot. |
| Part is reversed in the nest | Compare the overlay arrow on two opposite headings, then check Conveyor angle → W and the taught place W. |
| Cycle stops with a part possibly held | Stop the cell and its belt drive. Inspect the cup and nest. Use **Operate → Recovery** to reconcile the interrupted transfer before restarting. |

The screenshots and example values come from a virtual Delta X 2 cell. Physical accuracy, servo response under load, vacuum timing and belt slip must be measured on the installed line.
