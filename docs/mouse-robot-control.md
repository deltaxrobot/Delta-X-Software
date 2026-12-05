# Mouse control

1. Select the connected robot, then open **Manual control → Mouse**.
2. Click **Click to control XY**. The panel reads the current robot position. Once **Following XY** appears, move the pointer right for +X or up for +Y. You can release the mouse button and move across the robot window.
3. Click again or press **Esc** to stop. Switching tabs, hiding the panel, changing robots or switching windows also ends the session. When **Click to control XY** returns, click to start from the current position.

**Fine** reduces XY travel to one fifth of **Normal**. In window tracking these settings request 0.03 and 0.15 mm per logical pixel. Leaving the pad is fine. Leaving the application window ends window tracking.

**Wheel Z** enables vertical motion with the scroll wheel. It starts unchecked. Under **Settings**, adjust the speed limit (10–150 mm/s) and wheel step (0.25–2 mm per notch). Change these settings between sessions.

On Windows, **Settings → Screen-edge tracking** uses foreground raw mouse counts. Travel then depends on mouse DPI. If relative input fails, the session stops and the next click uses window tracking.

## Starting and stopping

Opening the panel leaves the robot available to other controls. Clicking the pad requests exclusive manual control, stops legacy jogging, selects G90 and reads PositionOffset. The cell must be Ready. A missing or invalid position prevents motion.

The [G-code motion engine](gcode-motion-engine.md) uses up to two outstanding segments and a short prediction horizon. Moving the pointer faster than the robot can travel builds up a target ahead of the robot. Clicking to stop discards unsent input. During **Stopping…**, previously committed moves and the braking segment finish. The controller resets the motion edge speeds with M205 S0 before releasing the lease. The displayed state reflects controller replies. Physical braking distance depends on the robot and payload.

If communication fails, read the status under the pad and resolve the connection or cell fault before retrying. Returning to a tab or reconnecting a device always requires a fresh click.
