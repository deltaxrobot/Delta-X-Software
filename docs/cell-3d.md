# Cell 3D

The Cell 3D workspace is currently hidden. Saved poses and their Tracking
integration are preserved. The steps below apply when the workspace is enabled.

Open **Workspace → Cell 3D** to lay out the devices in the current project.
There is no second device list to configure. Add robots, conveyors, encoders,
sliders, cameras and external devices from **Devices**. Select a registered
camera in **Object Detector → Detector input**. Camera rows and their Cell 3D
models keep the same ID when offline. The updated optional industrial camera
plugin reports discoveries and connections; legacy plugins without identity
signals cannot add reliable camera rows automatically.

To remove an offline device, open its **...** menu in **Devices**, choose
**Remove device...**, and confirm. Stop any program or tracking session first.
The device disappears from Cell 3D as well. Its ID and settings are kept;
use **Add device → Restore device** for a serial device, or add the same
camera again. If it was a detector source, select it again explicitly.

1. Choose a device in the scene selector or click its model. Picking from the
   scene highlights the inventory row without changing the manual jogging target.
2. The default **Orbit** tool changes only the view. To edit the model, choose
   **Move XY** or **Move Z**, or drag horizontally with **Rotate X/Y/Z** to
   change its roll/pitch/yaw angle. Use the six numeric fields for exact values.
3. **Apply pose** saves only the selected device. **Revert** discards its preview.
   Switching devices preserves previews within the session. Unapplied edits do not
   survive closing the project. Applying is disabled while an automation owner is active.

**Not placed** means the initial arrangement is illustrative, not measured.
**Placed** means someone saved a layout; it does not certify calibration. A
disconnected device retains its last applied layout and is marked offline.
Webcams are matched by OS device ID when available (otherwise by capture index;
verify after changing USB ports). The phone input represents one mounting station
per project, not a unique phone.

## Navigating the cell

| To | Gesture |
| --- | --- |
| Orbit around the view centre, including underneath | Left-drag in Orbit mode, or right-drag with any tool |
| Pan the view and its orbit centre | Middle-drag or Shift-drag |
| Roll the view | Alt + right-drag horizontally |
| Zoom towards a detail | Place the pointer on it and scroll |
| Orbit around one device | Select it and press **F** with the canvas focused |
| Recover the whole layout | **Fit view**; **Home** also restores the initial orientation |
| Inspect a standard view | Open the arrow beside **Fit view**: Top, Front, Right or Bottom |

The scene uses orthographic projection so parallel lines stay parallel. When
looking directly along the belt plane, an XY drag can only move a device along
the visible in-plane direction. Switch to **Top** for an unambiguous two-axis edit.
Changing the viewpoint never writes a pose or changes the physical camera.

## Coordinate convention

Positions are absolute in a common right-handed project frame, millimetres,
with +Z up. Roll, pitch and yaw are degrees about X, Y and Z. A local point is
mapped to the project frame by `T(X,Y,Z) × Rz(Yaw) × Ry(Pitch) × Rx(Roll)`.
The corner compass is fixed to the world; the axes on the selected model move with it.
The robot anchor is its upper base, not the tool tip. The conveyor anchor is the
centre of its top surface; the arrow indicates local +X. The camera looks along local −Z.
Models are schematic, not collision meshes, reach envelopes or measured fields of view.

## Tracking and camera coverage

- In **Object Detector → Track → Tracking runtime… → Conveyor direction**,
  **Automatic** follows the tracking encoder's configured conveyor. With one
  conveyor and no encoder route, it uses that conveyor. With several conveyors,
  select the belt explicitly if the encoder is not linked. Select
  **Direction-vector variable** to keep using the existing manual vector.
- In **Cell 3D**, select the conveyor, adjust **Yaw**, and choose **Apply pose**.
  Its local **+X** becomes the direction of positive encoder travel (after any
  existing encoder reversal). Existing objects keep their position, UID and
  angle. The next encoder delta moves them in the new direction. The amber
  markers show the current tracking list; orange-red markers are reserved.
- With a processed image visible in **Object Detector**, solve the detector
  mapping in **Calibrate XY…**. **Cell 3D** shows a
  cyan outline of the mapped image bounds. Use **Fit view → Frame vision
  coverage** if the area is outside the current viewport. **Apply mapping**
  uses the same four-point transform for detection and for the coverage outline.
  Lens calibration alone invalidates a previous planar mapping;
  solve the planar mapping again after editing lens, resize, warp or crop.
- Vision and tracking overlays use **Robot 1 (`robot0`)** as their XY
  reference; until its pose is placed, the project axes are used. Set
  **Overlay plane Z** to the world height of the surface you want to inspect.
  This is a display plane, not a calibration setting or a change to tracked Z.
  Camera coverage belongs to the selected detector profile and camera or
  image source. It does not move when the conveyor yaw is edited.

## G-Script

After applying the pose, a script in the same project can read, for example:

```gcode
#BeltAngle = #conveyor0.Pose.Yaw
#CameraHeight = #camera0.Pose.Z
```

Each device has the same six scalar fields: `Pose.X`, `Pose.Y`, `Pose.Z`,
`Pose.Roll`, `Pose.Pitch`, `Pose.Yaw`. Initial display suggestions are **not**
published as measured values. Layout data is separate from robot telemetry.
Applying a pose does **not** command hardware or replace camera calibration.
A 2D image-to-plane mapping alone is not a measured 3D camera pose.

## Integration test

In a separate CMake build directory configured with
`-DDELTA_X_CELL_SCENE_SMOKE=ON`, build `DeltaRobotSoftware` and run
`diagnostics/DeltaXCellSceneSmoke` (`.exe` on Windows). The test uses the
desktop widgets with isolated settings, three injected objects, the virtual
encoder and an in-memory image. It does not connect to any physical devices.
Set `QT_QPA_PLATFORM=offscreen` for unattended runs and optionally set
`DELTA_X_SCENE_SMOKE_ARTIFACTS` to an existing directory to save the before/after
coverage renders.
