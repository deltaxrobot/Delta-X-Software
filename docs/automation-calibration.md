# Automation calibration

Open **Program → Create → Automation setup → Calibrate**. Only required items appear. **✓** means the record still matches the configuration and measurements meet tolerance; **○** means missing, changed or out of tolerance. Hover over items, headers and buttons for instructions. The dialog leaves the main window available for jogging, position reads and existing device controls.

## Measure and apply

1. Configure robot, camera, encoder, tool, poses, speeds and I/O. Keep Logic preview enabled.
2. Select an item. **Teach** fits the model; **Check** holds independent measurements. **+ / −** adds/removes rows. **Paste** accepts tab/comma-separated columns without a header.
3. **Capture** copies the latest reported robot position or assigned I/O feedback. Request a fresh position after each jog. Enter independently measured references separately; Capture is not an independent accuracy measurement.
4. Set product-specific tolerances. **Solve** reports maximum/RMS error. **Apply** recalculates, verifies both sets and updates the recipe. Camera/encoder Apply updates device settings and requires stopped programs. These actions send no motion/output commands.
5. Complete **Trial** with independently measured achieved positions at the configured speed, tool and working height. Include destinations and workspace boundaries. Use controlled manual/test moves to obtain evidence; Trial does not run cycles itself.
6. **Save** retains recipe JSON, measurements, tolerances and results. Disable Logic preview, review G-Script and **Create programs**. Relevant changes invalidate affected records; remeasure/reapply marked items.

## Calibration items

| Item | Measurements | Applied result |
|---|---|---|
| W / U / V | Fixed XYZ, other joints at zero; sweep each joint separately from command 0 over 30–160° and measure a marker | Joint rotation axis, center on that axis and command-angle scale |
| Tool | Wrist XYZ/WUV and independently measured tool XYZ at multiple poses | TCP XYZ and flange-position compensation per cup/robot |
| I/O | Grip/release trials, expected versus observed | ON/OFF and feedback checks, or timed settling |
| Pick / Place / Destination | Teach contact poses; use separate Check observations | Poses and repeatability; actual accuracy is checked by Trial |
| Input / Output / Path frame | At least three non-collinear XYZ pairs plus Check points | Tray origin/3D basis; waypoint transforms |
| Camera XY | At least four pixel–robot XY pairs plus coplanar Check points | Session homography into the correct `robotN` frame |
| Encoder | Stop at several readings; record raw count and marker XY | mm/raw, datum and travel direction in the robot frame, including Reverse |
| Delay | Belt speed and longitudinal position error at several speeds | 0–1000 ms latency; compensates image encoder anchoring once, without accumulating on Refresh |
| Angle → W | Image angle and taught W command | Angle scale/offset; result UID must match the claimed part |
| Inspection / Codes / Machine I/O | OK/NG samples, every code, ready/busy/done/reset | Vision, routing and handshake checks |
| Trial | Independently measured Target versus Actual XYZ and applicable joint angles | Blocks generated live programs until sufficient evidence meets tolerance |

## Coordinate conventions

- Process pose XYZ is **TCP in robot coordinates**, in mm. Controller XYZ used for compensation must be the **Cartesian wrist datum**, without existing TCP compensation applied again.
- **W/U/V are individual joint angles**, in degrees. The current model uses serial W → U → V rotations with axes measured at neutral pose. Measure axes/TCP with suitable XYZ instrumentation. Coupled joints or other firmware conventions need a separate kinematic model.
- Tray/path W/U/V remain robot joint commands. Rotating a coordinate frame does not solve inverse kinematics to keep tool orientation normal to the surface.
- Camera XY is planar at the measured height, after configured lens/image transforms. One homography cannot cover different depths. Lens intrinsics belong in Camera Setup.
- Safe Z is the flange approach/retraction height. Compensated process targets must remain below it. The software does not check full collision geometry or all firmware joint limits.

## Save and rerun

Records bind relevant parameters, device settings and solved results. Imports enable Logic preview. Generated live programs contain calibration metadata and checksums; Run checks current configuration, evidence and source integrity. Edit the recipe and regenerate. Manual G-Script retains its existing execution rules; calibration does not certify arbitrary programs.

Stored configuration changes are detected; physical camera/robot movement without a setting change is not. Recheck after moving devices, changing tools, repairing mechanics or changing operating conditions. Measurements are supplied by the operator; the software cannot establish that they came from physical measurements.

All 20 templates have applicable checks, subject to [operation limits](automation-setup.md): separate robot workspaces, no general collision avoidance/shared-zone scheduling, force control or 3D vision. Synthetic/mocked tests do not replace physical cell acceptance.

## Tilted robot and camera

Enable **Tilted work plane** in Guided setup → Devices or Automation Setup → Cell. Correct lens distortion first. Teach at least four Pixel XY → Robot XYZ pairs on the **product contact plane**, with at least two independent Check points. Capture obtains tool-compensated TCP XYZ; enter pixel/reference measurements separately. Solve fits XY homography and `Z = aX + bY + c`, checking spatial XYZ errors in both sets. Degenerate samples, planes too steep for XY projection or excessive errors cannot be applied.

Encoder Teach includes Robot Z: stop a marker at at least three raw readings and check two separate locations. Scale is **3D travel** per raw unit; direction XYZ must lie in the camera plane. Compensation retains the image anchor across Refresh calls. G-Script exposes `Z`, `PlaneValid`, `NormalX/Y/Z`, `VelocityZ`; the compatible signature is `visionConveyor(camera, tracking, dx, dy[, latencyMs[, dz]])`.

Generated programs use position-dependent Z, SYNC XYZ and local approach/retraction along the normal by **Approach (mm)**. Transfers still use robot Safe Z. A measured Output 3D frame provides pocket XYZ/normals. Safe Z must clear the entire compensated pickup/tray region and approach distance. Recipes, profiles and source retain these values; older recipes default to XY and direction Z=0.

The normal controls the TCP path, not automatic tool orientation. Teach appropriate W/U/V for the physical mechanism. No general inverse kinematics is available. One plane does not infer variable part height or perspective at other heights; calibrate at the actual contact plane.

Conveyor → Box Simulation can exercise X/Y slopes, encoder Z and camera perspective. Generated measurements apply only to its virtual scene. Tests `tiltedCameraAndEncoderUseMeasuredXYZ`, `tiltedPlaneTrackingRefreshKeepsCaptureAnchor` and the two `inclined` integration cases check calibration, tracking, 18 placements into three boxes and project reopening.

## One camera, multiple robots, one conveyor

In **Automation Setup → 17 · Conveyor robots → Workers**, enable **Upstream camera**. Pickup selects one camera/encoder; Workers contains individual robot settings. Separate camera/encoder/Pick Z columns are hidden. Older recipes retain separate-camera mode.

Use one fixed Conveyor frame in mm, with Z=0 at the product contact plane. Measure structural reference marks near each robot against the same origin. The camera need not see every robot's pickup region.

1. **Tool / I/O**: measure each TCP and check grip/release. W/U/V remain joint angles.
2. **Camera · Conveyor**: correct the lens, teach at least four Pixel XY → Conveyor XY pairs spanning the image and two independent Check points. Homography handles a tilted camera. Capture does not put robot coordinates into Conveyor columns.
3. **Input · Encoder / Delay**: measure distance/direction in Conveyor coordinates, then image latency. One profile serves the shared belt.
4. **Conveyor → Rn**: stop the belt; enter at least three non-collinear Conveyor XYZ → Robot XYZ pairs and two independent Check points inside each robot's region. Capture reads robot TCP. Solve fits a rigid 3D rotation/translation; reflections, scaling errors and normals unreachable from +Z are rejected. Each worker stores its own transform.
5. **Place / Trial**: teach/check each robot's placement. Workers Bounds are robot coordinates. **Pick lead (ms)** is measured claim-to-held time; the part must remain in bounds for that interval. **Queue travel** must span camera to the last robot's region; **Queue age** must cover the minimum operating speed.

Generated source binds the shared camera/encoder and a worker-specific `visionRobotFrame`. The bridge retains parts outside the image, compensates encoder XYZ and transforms position, velocity and normal to each robot. An available worker receives an eligible downstream part in its region; parts missed upstream can reach the next robot. This is regional scheduling, without global cell optimization.

Each queued part has one claim. Completion, lease expiry or abandoned programs prevent uncertain parts being reassigned. New tracks near encoder-predicted positions attach to the old UID; ambiguous candidates fault the queue. **Identity tolerance** must exceed verified tracking error and stay below half the minimum part spacing. Sliding, overlapping or height-changing parts require additional sensing/observation beyond this model.

The queue caps 2048 parts, 8192 track links and configured age/travel. It is session state, without automatic restart recovery. After camera/encoder loss or profile changes, stop workers, reconcile held parts and clear the **entire** belt before `visionQueueReset(camera)`. Reset checks live/empty camera data and no other encoder-bound workers; an empty image does not prove off-camera belt sections are empty. Rebind frame/queue afterward. `QueueCount`/`QueueFault` appear in G-Script results, vision variables and camera status.

Physically separate robot motion volumes remain required. Claims do not replace overlapping-zone interlocks/collision design. Tests `sharedConveyorKeepsIdentityOutsideCameraAndTransformsEachRobot`, `sharedConveyorHasOneCameraEncoderAndIndependentRobotFrames` and `sharedConveyorGeneratedWorkersUseRealBridge` use virtual data/devices. The last executes two generated pickup/release programs through the real bridge; the second robot starts after the part leaves the image. Conveyor → Box GUI simulation still models one robot.

## One upstream camera and a belt without an encoder

For observed belt displacement, use [webcam belt markers](multi-camera-vision.md#measure-belt-travel-with-a-webcam).
The following procedure uses a measured constant speed.

**Try the 3D example.** Open **Operate → Examples → Upstream pick · No encoder**. Under **Devices**, connect the simulated robot and conveyor. In **Devices → Cameras**, start **camera0**, then run **Upstream pick** in **Program**. The example starts the belt at 35 mm/s, tracks a part after it leaves the image, turns W to 45° for pickup and places the part at the taught destination. One run completes one cycle.

**Set up a physical cell**

1. Under **Devices → Encoder**, select **Virtual Encoder** for the tracking source. Run the belt steadily at production speed. Mark conveyor +X along travel and Z=0 at the part's pickup height.
2. In **Automation Setup → 17 · Conveyor robots**, enable **Workers → Upstream camera** and keep one worker. Select the camera and tracking ID. Enter the robot model in the device setup, its axis count in the worker, the pickup bounds in robot coordinates, the destination, the gripper output and its feedback signal. Select **Timed grip** only when intentionally using a settling delay.
3. In **Calibration**, teach the camera-to-conveyor mapping and the conveyor-to-robot frame with the separate check points described above. Teach the TCP, W joint when used, safe height and place pose. The frame rotation accounts for the slope of the belt relative to the robot.
4. In **Input · Measured speed**, time a mark over a measured distance at the operating speed. Enter three fit runs and two independent check runs in milliseconds and signed millimetres. **Apply** sets the tracking speed in mm/s. Measure the camera delay and complete the placement trials. Set queue travel and age to cover the distance and time between detection and pickup.
5. Generate the program. For one XYZ or XYZ/W robot, a fixed pickup angle and a stationary destination, it calculates the approach and contact times using the selected model and current robot pose. Start with one cycle. Inspect the pickup error near both ends of the work zone at the intended speed.

**Watch the estimates.** A claimed part reports `MotionSource`, `ObservationAgeMs`, `ExtrapolatedMm`, `ContactMs` and contact XYZ. `EstimatedSpeed` means the part's location beyond the image comes from the measured constant speed. A belt running 2 mm/s faster than measured moves a part 4 mm farther in two seconds. The upstream camera cannot observe downstream slipping, a stalled belt or an unexpected speed change. After changing speed, remeasure and apply it, clear the belt and reset the queue before resuming.

**Recover a held part.** If a cycle stops after the gripper command, open **Operate → Recovery**, inspect the tool and destination, and reconcile the recorded part before restarting. A timed grip records timed evidence. A feedback-equipped gripper must confirm pickup and release.

## Fixed-pitch boxes on a second conveyor

Enable Multiple robots → Output → **Moving fixed-pitch boxes**. Calibrate **Output · Encoder** in C2, **Output → Rn** per robot, **Box pitch / datum**, **Fixed boxes** and individual Angle → W when orienting parts. C2 Z=0 is the contact plane inside the box; the source camera observes C1 only. Trial must check moving placement, head/handle orientation and pocket claim-to-release timing.

Pitch/datum uses encoder mm with tracking direction applied and consecutive box indices; tolerance is in mm. Before each session, align a fixed empty reference box to the mechanical datum, stop the belt and run Register empty box phase separately. The current encoder value becomes the session datum, without restoring the old calibration count. Phase/lease/ledger is not saved for production resume. See the [operator guide](spoon-two-belts-operator-guide.md).
