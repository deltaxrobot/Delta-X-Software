# Programming Delta X

## Your first run: no devices

In **Program**, select an idle worker and choose **New**. This program writes
one project variable, repeats three times, and checks its own result:

```gcode
#Learn.Total = 0
FOR #Learn.i = 1 TO 3
    #Learn.Total = #Learn.Total + #Learn.i
ENDFOR
assert(#Learn.Total == 6, "Unexpected sum")
logMessage("PASS: total is 6")
```

Choose **More → Validate syntax**, then **Run**. In **Inspect → Watch**,
look for `Learn.Total = 6`; the worker should finish without sending a device
command. Change the last loop value to 4 and run again: the sum is now 10,
so the assertion should fail. Inspect **Problems**, the worker state and
`GScript.thread0.LastError` (substitute the actual worker ID). This is a
way to learn how faults look without involving hardware.

When creating a file from the program explorer, select a folder and enter a file name. If the name already exists, choose another name. The existing file is preserved.

The Program terminal keeps a short live history. It starts a fresh buffer after 200 lines or when incoming text would exceed 65,536 characters. An oversized message displays its most recent text.

## What do you want to do next?

| Task | Read or try |
| --- | --- |
| Write conditions, loops, functions and reusable blocks | [Language and runtime](gscript-runtime.md) and the [language example](../script-example/gscript-command-tour/00-language.gcode) |
| Find a command's exact arguments | [Signatures in this build](command-signatures.md), then [command effects and examples](programming-commands.md) |
| Calculate, measure or transform a point | [Math](../script-example/gscript-command-tour/01-math.gcode), [Geometry](point-tool-calibration.md), [tray-to-robot preview](../script-example/robot-workshop/05-tray-to-robot-preview.gcode) |
| Send a G/M command or read a response | [G-code by device and firmware](programming-gcode.md) |
| Use a camera, conveyor or several workers | [Detector tools](detector-tools.md) and [multi-robot sorting](multi-robot-conveyor-sorting.md) |
| Program visually, from the terminal or through a plugin | [Blocks](block-programming.md), [CLI](cli.md), [plugins](plugin-system.md) |
| Commission a program on a machine | [Acceptance checklist](gscript-acceptance-checklist.md) |

To try the tray preview, save a point set named `PickPositions` in tray
coordinates and a transform named `TrayToRobot` in Geometry. The example
maps the first point into robot XY and logs the result without moving the robot.

Search by command, variable or task. Select a matching topic or example;
Enter finds the next occurrence on that page. Examples in this reader are
read-only. Before opening one in Program, check its first lines and the
[command tour's run modes](gscript-command-tour.md): some examples move
hardware, change project data, require an isolated runner, or intentionally fail.
