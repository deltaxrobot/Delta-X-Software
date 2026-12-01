# Workflow Composer verification — 2026-10-08

This change introduces composable worker/step/procedure documents over the existing
G-Script runtime and calibrated recipe operations. The recipe catalogue remains
an operation library, not the set of allowed workflow graphs.

## Automated evidence

- Automation Setup: 82 passing cases, including all 20 operation adapters,
  procedure/branch/wait/resource graphs, malformed source rejection, calibration
  seal regeneration, continued tray indices and grid exhaustion, motion-only
  paths, multiple saved workflows and procedure rename reference migration.
- Control plane: 52 passing cases. Auxiliary robot/device Stop commands are
  covered; calibrated grippers retain their state.
- G-Script runtime: 157 passing cases. Three complete repeated runs passed, then
  the final compiler build passed again. New cases execute real generated code:
  timed signal timeout branches, procedures, repeated tray calls, pure positioning,
  external-effect-free preview and two workers serializing a shared resource.
- Existing two-robot/two-encoder moving-pocket tests also run a composed workflow
  through the actual VisionScriptBridge. The mock now models following SYNC
  velocity between commands and compares release against current conveyor time,
  avoiding a comparison between predicted robot pose and an old encoder sample.
  The encoder-loss case must still prevent release.
- Full application integration: 29 passing cases before the final dialog
  initialization adjustment. Focused tests afterward cover Composer creation,
  operation storage without program installation, template handoff, keeping an
  unsaved manual program, regenerating the same sealed worker, running preview
  without device/detector requests, Help starter loading and portable cell export/
  import of workflow drafts/library. Source changes to native initialization are
  checked again in the focused run.
- Dark and Light screenshots: `build/workflow-screenshots/workflow-*.png` at
  1180 × 760. Source preview does not wrap. Labels/controls fit; detailed step
  semantics and validation messages live in tooltips.
- Repository/architecture gates and 14 tooling tests passed. CMake Release desktop
  build passed. Deployment check returned `deploymentCheck: true` and
  `hardwareCommands: 0`.

Reports are in `build/workflow-final-tests.json`,
`build/workflow-runtime-verification.json`, `build/workflow-final-setup-tests.json`,
`build/workflow-final-ui-tests.json` and `build/workflow-portable-test.json`.

## Native macOS observation

Native Training Help rendering was verified. Accessibility scans initially caused
EXC_BAD_ACCESS in `libqcocoa.dylib` on the GUI thread, entered from AppKit
`accessibilityArrayAttributeCount` / `AXCopyHierarchy`. The captured stack is
`build/workflow-native-crash-stack.log`; it contains no workflow execution frame.
A [similar upstream Computer Use report](https://github.com/openai/codex/issues/41374)
identifies the selected-children route. This similarity is an inference, not proof
that every Qt accessibility crash has the same cause.

The application now populates imported workflows before showing the native dialog,
and uses `QItemSelectionModel::NoUpdate` for initial inspector focus instead of
preselecting virtual tree cells before the window is shown. User-driven tree
selection and accessibility remain enabled. Native verification after this
adjustment: opening the Help starter, selecting Read detector by mouse, closing
and reopening Composer all completed with full accessibility-tree reads and no
crash. The native window displayed the imported Controller workflow in Logic
preview. This verifies that specific sequence, not a universal fix for upstream
Qt accessibility defects or acceptance on real hardware.

## Acceptance limits

No physical robot, encoder, camera or gripper was used. Logic preview substitutes
selected branch outcomes; it is not a physical motion simulator. The existing
Cell Simulation and runtime mocks provide separate coverage. The software does not
prove collision-free paths, add new robot kinematics or automatically support
unimplemented device protocols. Recipe operations keep their own loop/timeout and
Recovery behavior; Composer's transition counter bounds its own tree execution.
