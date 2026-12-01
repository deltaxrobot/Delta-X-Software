# UI, UX and flow review — 8 October 2026

The main customer workflows are usable in simulation, but the review found
navigation, feedback and layout problems. The changes below repair those
specific problems. This is an evidence-based review, not a claim of perfect
usability or physical commissioning.

## Review method

- Native macOS application, built from this workspace, running in the separate
  Training profile. Physical device routes are blocked in this profile.
- Native laptop window: 1512 × 855 logical pixels, Retina display. Inspected
  screenshots and accessibility state; operated buttons and keyboard directly.
- Composed MainWindow/RobotWindow tests at 1280, 1440, 1512 and 1920 × 800,
  Dark/Light, with a 13-point application font. These are offscreen diagnostics.
- Automated workflow, camera, recovery, persistence, mouse, drawing and plugin
  regression suites. They complement native inspection; they do not establish
  hardware readiness or novice-user task success.
- Kept existing cells and customer files. Review simulation: **Feeder → Tray ·
  Simulation 3**, scope `cell_9551042500c44763ab976bcb37c5e769`.

## Customer flow

```mermaid
flowchart LR
    A[Create / import cell] --> B[Devices]
    B --> C[Camera Setup]
    C --> D[Workflow and calibration]
    D --> E[Generate / review / save programs]
    E --> F[Select job in Operate]
    F --> G[Run and monitor]
    G --> H[Production report]
    G --> I[Stop / fault]
    I --> J[Inspect and reconcile]
    J --> F
    D --> K[Detector details]
    K -->|Workflow: return to same step| D
```

## Findings and repairs

| Finding | Repair | Evidence |
|---|---|---|
| F8 meant stop in Operate and next video frame in Detector. Stop did not extend to setup dialogs. | Reserve plain F8 for controlled stop. Resolve the focused dialog's cell before the selected cell. Video stepping uses Ctrl+Right. | Two-cell keyboard test; native wizard stop and Operate Stopped state. |
| Detector detour deleted the guided dialog and made the user find it again. | Preserve the hidden wizard and add Workflow in the workspace tab bar. Refresh camera names/settings on return. | Same dialog instance, step, recipe fields preserved; native Camera → Detector → Camera return. |
| Devices navigation focused a hidden panel on small windows. | Explicitly reveal the panel when Devices is requested. | Composed navigation test and native Devices action. |
| Native device controls were clipped; original offscreen checks missed the composed layout. | Bound splitter allocation, stop inactive tab pages from forcing the shared stack width, enable tab scrolling/elision and let robot selection shrink. | Composed tests check both panels, host width and connection-button containment at four widths. Native checks remain essential. |
| Camera commit buttons were inside the scrolling form. | Keep Apply/Discard and feedback outside the scroll area; scroll only form sections. | Composed containment/ancestry checks; native visible footer. |
| Camera, Drawing and Plugins competed with permanent device/system controls for space. | Start those workspaces with the panels collapsed; retain explicit user choices and one-click toggles. | Native Camera Setup and source review; layout tests. |
| Simulation exposed an editable internal cell UUID as a camera address. | Hide address for Simulation, retaining the source binding internally. | Native Source tab shows Name and Simulation only. |
| Empty Operate cells told users to select programs they could not select. | Show Create program, Select programs or Review programs according to the actual blocked state. Start remains guarded. | Empty-cell actionable setup test. |
| Remove job appeared usable with Custom selection but did nothing. | Disable it without a selected preset and while busy. | Native disabled Remove in Custom selection; regression suites. |
| Manual transform utilities looked like the production calibration workflow and contained lengthy permanent instructions. | Rename the module Point tools; add Workflow calibration entry; move method/section explanations into tooltips and the local guide. Reduce collapsed section height. | Native Point tools inspection and desktop build. |
| After a controlled stop the guided Run action was disabled without explaining the next step. | Show stop/recovery reason and the required Reset scene or Operate acknowledgement. Disabled Run has an actionable tooltip and respects camera/calibration checks. | Focused stop test; native stop flow. |
| Mouse Control tooltip described only hold-and-drag despite supporting continuous movement. | Describe both modes and wheel Z control. | Native tooltip inspection; mouse suite. |
| Program toolbar actions clipped beside the device panel. | Group program creation in Create; make Files collapsible and shorten/shrink thread selection. Keep Run and Validate in view; opening Files on a narrow module collapses the device panel to make room. | Composed program-control visibility/containment checks and native editor review. |
| Save could remain Unsaved after a successful commit because G-Script completion refresh marked runtime changes dirty. | Remove dirty marking from completion refresh; unchanged persistent batches and runtime-only removals do not mark the workspace dirty. Preserve dirty feedback for actual editor changes. | Two-cell Save/runtime/edit regression and variable-manager tests. |
| Switching programs discarded the previous editor draft and marked a read-only selection dirty. | Keep the previous draft in its worker source before changing selection; load the next source against its clean baseline. Workspace Save captures all drafts. | Two-program switch/save/readback test. |
| Programs navigation relied on the optional block editor's wrapper; without that plugin it could remain on Detector. | Fall back to the standard G-Script page when the wrapper is absent. | Composed Camera → Programs navigation asserts the active module and visible controls. |

## Coverage and limits

| Area | Review coverage | Remaining acceptance work |
|---|---|---|
| First launch, navigation, empty state | Native Operate/Setup; actionable empty-cell tests | Timed tasks with new operators |
| Cell creation and import/export | Native isolated simulation creation; package/workspace integration tests | Native file-picker roundtrip on each target OS |
| Save and reopen | Native close/reopen retained generated feeder program and recipe; persistence tests | Customer storage devices and interruption tests |
| Robot setup and manual controls | Native Control layout; 3/6-axis Dark/Light form tests; mouse regression | Physical robot, homing, output feedback and host mouse capture |
| Conveyor, encoder and sensor bindings | Source review; complete conveyor-box simulation tests | Physical devices, firmware timing and signal wiring |
| Camera Setup | Native Source/Image/Coordinates navigation and preview; drafts/apply/geometry tests | Actual lenses, camera models and lighting |
| Multi-camera detection and tracking | Native detector inspector; multi-camera suite and G-Script integration | Customer camera count, throughput and algorithm assets |
| Guided feeder-to-tray | Native five-step setup, simulation calibration, program creation and 6/6 placement; return-flow tests | Physical commissioning |
| Moving conveyor-to-box | Full flat/inclined simulation, encoder and indexed sensor integration | Native customer cell and real conveyor timing |
| Shared camera / multiple robot calibration | Calibration/automation regression and source review | Measured installations and multi-operator teaching |
| Program G-Script | Native generated program/editor; validation, job and worker integration tests | Novice editing, diagnostics and debugging tasks |
| Start, stop, fault and recovery | Native F8/Stopped/disabled Start; simulated faults and reconciliation tests | Machine-specific operator acceptance |
| Production | Native report displayed 6 simulated placements separately from physical evidence; report tests | Customer reporting templates |
| Drawing | Native canvas, tools, scrolling forms, export state; drawing regression | Native vector/raster import and editing tasks |
| Plugins | Native empty manager, folder/docs/permissions entries; plugin manager tests | Installed plugin UI and platform-specific integration |
| Advanced variables | Navigation/source review; persistence tests | Engineering workflow review with actual projects |
| Help | Native local guide rendering, search field and diagnostic export entry | Search relevance and support-team acceptance |
| Settings | Native editor settings, backup/restore distinction; Dark/Light regression | Auto theme and accessibility at customer display scaling |

## Verification results

- Nine suites: **304 Qt passes, 0 failures, 1 optional skip**, including suite
  setup/cleanup. DXV1 protocol: **3 Python tests passed**, counted once.
- Full application integration: 27 Qt passes. The final Files accessibility
  change is additionally covered by 12 focused cases (14 entries including
  setup/cleanup), all passed; these are not added to the broad total.
- Native final checks: Program/Robot controls visible, Files opens by mouse
  and accessibility, compact Point tools, Camera detour/return, F8/reset,
  **6/6 placements Complete**, and Saved after restart and explicit Save.
- The skipped real YOLO inference check requires a local detection ONNX model
  via `DELTA_YOLO_TEST_MODEL`; no model asset was supplied for that check.

## Verification artifacts

- Combined evidence and source/build hashes: `build/ui-ux-verification.json`.
- Final focused layout/flow checks: `build/ui-ux-focused-final.json`.

- Desktop build: `build/ui-ux-desktop-build.log`.
- Final complete application integration: `build/ui-ux-cli-final.json`.
- Theme and persistence tests: `build/ui-ux-theme-final.json`.
- Camera, automation, recovery, mouse, drawing and plugin regression: `build/ui-ux-support-final.json`.
- Composed offscreen previews at 13 pt: `build/ui-ux-review-final/`.
- Native Training logs: `build/ui-ux-review-native*.log`.

The earlier `strengthening-final` distribution predates this UI review. The
updated executable is in `build/bootstrap-release/DeltaRobotSoftware.app`;
these UI edits are not claimed to be in that earlier distribution.

Before describing the UI as release-accepted, repeat native checks on Windows
and Linux, verify 100/125/150% display scaling, and observe new operators
performing setup, product changeover and recovery without coaching. Simulation
results and a software Ready badge do not establish physical machine readiness.
