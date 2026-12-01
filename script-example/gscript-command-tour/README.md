# G-Script command tour

Start with `00-language.gcode`, `01-math.gcode` and `03-points-and-map.gcode`.
They execute without device commands and report PASS on success.

Read the [complete guide](../../docs/gscript-command-tour.md) for coverage,
CLI commands, isolated testing, and physical-hardware limitations.

Files marked **ISOLATED HARNESS ONLY** must not run in a live project.
Never manually set `Examples.Isolated`. The variable is not a sandbox switch.
`90-*` and `91-*` intentionally fail; the test runner checks these failures.

Run the whole suite from the repository root:

```powershell
python tools/run-tests.py --test gscript_runtime --test cli_integration --test gscript_analyzer --test control_plane --jobs 4
```

`15-object-detector.gcode` exercises the multi-camera Object Detector bridge.
Set its camera ID and source first. It starts/stops that camera and demonstrates
claim acknowledgements, with no robot or I/O commands.

`17-automation-state-machine.gcode`: software-only retries and atomic station handoff; no robot or camera connection needed.

The [upstream camera example](../object-detector-pick-place/upstream-speed-only.gcode) runs the saved pick profile with approach and contact replanning, grip feedback, and recovery checkpoints. Open **Operate → Examples → Upstream pick · No encoder** to run it in 3D.

The [belt speed test](../object-detector-pick-place/belt-speed-tune.gcode) demonstrates live feed changes at the A–B cycle boundary and a position-verified stop at A. The example opens in preview mode.
