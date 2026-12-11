# G-code: choose the receiving device

G-Script is interpreted by the desktop worker. A line such as
`#X = 10` changes a project variable. A line such as `robot0 G01 X[#X]`
instead evaluates the X argument and sends a motion command to the robot.
Opening the reference or validating syntax does not send that command.

## Before using a G/M code

1. Identify the device, robot model and firmware revision. The same M number
   can have different effects on a robot, a conveyor and an I/O controller.
2. In the matching manual, check required parameters, units, supported axes,
   absolute/relative mode, work offsets, side effects and expected reply.
   In particular, do not assume a feed unit from a different CNC controller.
3. Address the device explicitly. Test communication with a supported
   read-only query before considering any motion or output change. In a
   response-bearing call, set a finite timeout and inspect the reply.

```gcode
; Read-only; requires robot0 with support for the Position query.
send(robot0, "Position", #Learn.PositionReply, 1000)
```

## Common lookups

| Task | Where to look | What to check |
| --- | --- | --- |
| Linear travel (G0/G1), arc (G2/G3) | Robot motion table | Frames, feed, interpolation, limits and the whole path |
| Dwell (G4), home (G28), absolute/relative (G90/G91) | Robot positioning and time commands | A home command causes motion; check timing units and persistent mode changes |
| Tool on/off (M3/M5), outputs, motor power | Model-specific tool and I/O tables | Installed tool, pin assignment, polarity; disabling motors may drop a load |
| Speed/position (M310–M313), encoder (M316/M317) | Matching conveyor or encoder table | Device mode, signed speed, origin and whether a query option resets state |
| Command accepted but not completed, missing response | Device's protocol and runtime diagnostics | An acknowledgment can mean accepted rather than physically finished |

## Offline and online references

The [offline Delta X 3 baseline](robot-firmware-delta-x-3.md) documents a
specific reviewed firmware (1.08), not every Delta X controller.
For the full command tables, parameters and response examples for a different
device, choose its **official online reference**:

| Controller | Official reference (internet required) |
| --- | --- |
| Delta X 1 | [X1 G-code](https://docs.deltaxrobot.com/reference/gcodes/gc_x1/) |
| Delta X 2 / 2 Plus | [X2](https://docs.deltaxrobot.com/reference/gcodes/gc_x2/) · [X2 Plus](https://docs.deltaxrobot.com/reference/gcodes/gc_x2_plus/) |
| Delta X 3 | [Earlier firmware](https://docs.deltaxrobot.com/reference/gcodes/gc_x3/) · [Newer firmware](https://docs.deltaxrobot.com/reference/gcodes/gc_x3_v2/); match the revision stated on the page |
| Delta X S | [V4](https://docs.deltaxrobot.com/reference/gcodes/gc_xs_v4/) · [V5](https://docs.deltaxrobot.com/reference/gcodes/gc_xs_v5/) |
| Conveyors and encoders | [Short Conveyor](https://docs.deltaxrobot.com/reference/gcodes/gc_short_conveyor/) · [Desktop Conveyor](https://docs.deltaxrobot.com/reference/gcodes/gc_conveyor/) · [X Conveyor / X Encoder](https://docs.deltaxrobot.com/reference/gcodes/gc_industrial_conveyor/) |
| Slider X | [Slider X G-code](https://docs.deltaxrobot.com/reference/gcodes/gc_slider/) |

For a custom device or unlisted firmware, use its provider's protocol.
A command appearing in autocomplete is not evidence that your controller
supports it. For recovery, see the [runtime guide](gscript-runtime.md);
for physical validation, see the [commissioning checklist](gscript-acceptance-checklist.md).
