# Feeder-to-tray usability and simulation validation

Scenario: stationary camera detects components on a vibratory feeder; one robot
with output-driven gripper fills a planar tray. Review date: 2026-10-06.

The initial journey required finding Pattern packing among twenty recipes,
configuring the camera in a separate editor, managing external program files and
manually choosing workers. Closing the recipe editor lost ungenerated changes.
There was no executable virtual feeder/robot scene. During iterative testing,
additional faults were found in calibration display refresh, phantom program
entries, duplicate generation, saved-state validation and interrupted-cycle reset.

## Acceptance criteria

| Criterion | Implemented verification |
| --- | --- |
| Discoverable entry | Operate → Try simulation; Program → Feeder → Tray; resume via Workflow |
| Understandable sequence | Five steps; short labels, contextual tooltips, expandable advanced options |
| Camera evidence | Live processed pixels, boxes and UIDs; camera and algorithm selection |
| Useful configuration | Robot, outputs, feedback, pulse/settle, heights, region and numbered tray |
| Early correction | Reject invalid capacity, overlapping/out-of-bounds virtual pockets, shared outputs and missing calibration |
| Calibration consistency | Native solvers and independent Check samples; applied records refresh immediately; hardware guard rejects virtual evidence |
| Executable process | Real detector/tracker, G-Script and broker place six parts; scene follows commands and outputs |
| Bounded fault handling | Retry a grip miss; refill an empty feeder; jam exhausts retries; offline camera faults |
| Recovery | Stop with held part retains it; stop during feeder pulse switches D1 off; confirmed virtual reconciliation permits restart |
| Continuity and presentation | Save generated Operate job; reuse intact worker; preserve edits/drafts; reopen guide; compact and light-theme screenshots |

Native UI interactions exercised camera/tool/tray/calibration/run, invalid tray
capacity, calibration tables, source expansion, completion and recovery controls.
Qt integration tests execute the process and negative scenarios without physical
devices. Model tests reject low lateral travel, out-of-bounds moves, release away
from an empty pocket and reset while holding a part; they check independent cells
and camera/feeder/grip fault injection. The source and tests are authoritative;
this checklist is not proof of universal subjective UI satisfaction.

## Reproduce

Build with Qt 6 and OpenCV using the repository bootstrap instructions. Launch
`DeltaRobotSoftware --training`, then choose Try simulation. The executable uses
a separate training profile and prevents physical command routes.

Run the focused suites with:

```sh
python3 tools/run-tests.py --test cli_integration --test automation_setup \
  --test multi_camera_vision --test control_plane --test cell_recovery \
  --test gscript_runtime --test variable_manager
```

Set `DELTA_CUSTOMER_SCREENSHOT_DIR` to an output directory to save completed,
800×600 and light-theme guide views. The integration test covers full placement,
grip retry, refill, jam, stop while gripping, stop while feeding, offline camera,
checkpoint reconciliation and restart after reopening the guide.

## Commissioning boundaries

The virtual scene is deterministic, three-axis, planar, and uses fixed-sized
unrotated components. Other detection algorithms are configured in the normal
Detector workspace; YOLO requires a user-provided model. Motion is committed when
a virtual command is dispatched, with delayed acknowledgements, rather than
integrating velocity and acceleration. It does not certify physical timing,
robot kinematics, gripper performance, lighting, part overlap, collision clearance
or firmware stop behavior. Calibration on real equipment and a representative
operator usability session remain necessary before rating the complete deployed
system as 10/10.
