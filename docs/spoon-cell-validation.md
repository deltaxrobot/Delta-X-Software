# Spoon cell verification

2026-10-08 · macOS ARM64 · Qt 6.10.1 / OpenCV 4.13.0.

Guide: [2 robots, 2 belts, 2 encoders, 1 camera](spoon-two-belts-operator-guide.md). Starter: [uncalibrated recipe](examples/spoon-two-belts.recipe.json).

## Recorded software results

| Suite | Pass | Fail | Skip | Coverage |
|---|---:|---:|---:|---|
| Automation setup | 72 | 0 | 0 | Recipes, calibration, generation, UI, ledger |
| Multi-camera vision | 76 | 0 | 1 | Directed angles/grasp points, tracking, geometry |
| G-Script runtime | 151 | 0 | 0 | Actual programs with real bridge and virtual devices |
| CLI integration, full | 27 | 0 | 0 | Workspace, Program, Operate, save/restore |
| CLI integration, final focused run | 4 | 0 | 0 | Help → starter → generate/run preview; jobs and Stop |
| Control plane | 52 | 0 | 0 | Broker and controlled stops |
| G-Script analyzer | 20 | 0 | 0 | Analysis and command catalog |

Qt totals include init/cleanup; they are not use-case counts. Full CLI tests preceded the final changes; two affected cases were rerun afterward. Python DXV1: three passed. Actual YOLO inference was skipped without an ONNX model; these results do not prove YOLO spoon orientation.

Desktop compilation passed. Offscreen startup returned `deploymentCheck=true, hardwareCommands=0`. Architecture/repository checks passed, with five recorded legacy repository artifacts.

## Tested behavior

- Two workers share one camera with independent source/box encoders and individual source transforms.
- One/three cycles per robot, including six spoons into six unique pockets. No duplicate part UIDs/tokens/pockets; the downstream robot claims after the part leaves the image.
- XYZ/W checked at grip/release and box position refreshed from its encoder. Output encoder loss before release suppresses the release command.
- Expired/abandoned leases become uncertain; normal worker completion permits another worker in the same phase. 10,000 updates check bounded history.
- Eight synthetic spoon directions distinguish the wide end; symmetric shapes have no valid direction. Wide-end pickup differs from box center.
- Starter imports retain Logic preview without invented calibration. Five programs are generated with editor drafts preserved; preview sends no device/detector requests.
- Operate rejects mixed phase/belt/production selection. Guide links open the matching dialog.

Qt widget renders in `build/spoon-ui-review` cover Help, Output, Workers and Calibrate. This historical check was offscreen; the Mac was locked during that native verification attempt. There is no dedicated two-robot GUI scene; integration uses the test runner.

## Physical acceptance still required

No physical robot/encoder/camera was available to accept Delta X S rotary capability, TCP/joint limits, SYNC/release timing, actual spoon lighting, acceleration/slip errors or collision clearance. Every pocket is assumed to hold one fixed empty box; encoders do not prove presence/emptiness. Mechanics/operation must guarantee these conditions or add sensors and workflow logic.

Logs, timestamps and test/desktop binary SHA-256 are recorded in `build/spoon-verification.json`. The uncalibrated starter is not a live machine configuration. Results above describe that recorded run, not every subsequent software revision.
