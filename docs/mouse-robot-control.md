# Mouse control

1. Select the connected robot, then open **Manual control → Mouse**.
2. The map shows the robot's reach seen from above: +X to the right, +Y up. The dot is the tool. The bar on the right shows Z, with the Z floor in red. The position above the map is in G-code coordinates. Points taught under **Geometry → Points** appear on the map with their names.
3. Choose a mode above the map:
   - **Follow**: the robot follows the pointer while you hold the button.
   - **Place**: you set a target first, and the robot moves only when you press **Go**.

**Esc**, switching tabs or windows, changing robots and losing the connection stop the robot in both modes.

## Follow

Hold the left mouse button on the map. The tool goes to the point under the pointer and follows it while you hold. Release the button to stop.

Hold the Z bar instead to move Z only: the tool keeps its X and Y and goes to the height under the pointer. Release to stop.

**Wheel Z** lets the scroll wheel change Z while you hold the map: up for +Z, down for −Z. It starts unchecked.

## Place

1. Click the map to set the target, shown as a dashed ring. Drag to adjust it. Nothing moves yet.
   - A click near a taught point takes that point's X, Y and Z. Its name shows next to the target.
   - Elsewhere, X and Y snap to the **Snap grid**, and Z stays as it was. The first target takes the tool's current Z.
   - Hold **Alt** while clicking to place the target exactly under the pointer.
2. Set Z with the scroll wheel over the map (no button needed), or click or drag on the Z bar.
3. Press **Go** or **Enter**, or double-click the map, to move there. Double-clicking sets the target and moves in one step.

While the robot moves, **Go** becomes **Stop**. Press it or **Esc** to halt the robot. The target stays, so you can press **Go** again.

The target never leaves the reach. If it was set outside the reach or below the Z floor, it is moved to the nearest allowed point and the label says "limited".

## Reach and Z floor

The robot never leaves its reach: a radius around the robot axis and a Z range. If you point outside the reach, the target stops at its edge and the status says so. The map is drawn in G-code coordinates: if the user origin has been moved, the circle moves with it.

Built-in reach:

| Model | Radius | Z range (robot coordinates) |
| --- | --- | --- |
| Delta X 2 | 160 mm | −450 to −235 mm |
| Delta X 3 | 170 mm | −518 to −300 mm |

Delta X 1 and Delta X S have no built-in reach. Enter **Reach radius**, **Lowest Z** and **Highest Z** under **Settings** before the first use. The robot cannot move with the mouse until a reach is set. These values are kept for each robot and model.

## Settings

| Setting | What it does |
| --- | --- |
| Z floor | Lowest Z for any mouse move, in G-code coordinates. Set it above the table, fixtures and parts. |
| Wheel step | Z distance per wheel notch, 0.25–2 mm. The wheel stops at the Z floor and at the top of the reach. |
| Snap grid | Grid for Place targets in X and Y, 0–50 mm. **Off** turns grid snapping off. Taught points still snap. |
| Map rotation | Turns the map 0°, 90°, 180° or 270° counterclockwise, so it matches where you stand at the robot. The axis labels turn with it. |

All settings and the chosen mode are kept for each robot.

**Speed** sets the highest speed of mouse moves (10–150 mm/s). A point far from the tool is reached at that speed.

## Starting and stopping

When the panel opens, it reads the robot's position (`PositionOffset`, then `Position`) to draw the tool. It sends nothing else until you hold the map in Follow mode or press **Go** in Place mode. Setting a target in Place mode sends nothing.

Each move requests exclusive manual control, stops legacy jogging, selects G90 and reads the position again. The cell must be Ready. A missing or invalid position prevents motion.

The [G-code motion engine](gcode-motion-engine.md) plans short moves toward the target. Delta X 2 receives one XYZ move at a time and confirms completion before the next move. Its G01 commands carry only XYZ and feed because the firmware interprets S on G01 as an end-effector command. Delta X 3 and Delta X S support up to two queued moves with explicit start and end speeds.

When you release, press **Stop** or the tool reaches a Place target, the controller discards unsent motion and waits for the last committed move and any braking segment to finish. The panel then reads the stopped position.

If communication fails, read the status under the map and resolve the connection or cell fault before retrying.
