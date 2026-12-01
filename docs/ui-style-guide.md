# Delta X UI Style Guide

Delta X uses the **Industrial Workstation** visual style: a neutral,
medium-density interface designed for long-running machine operation. Blue is
reserved for primary actions and selection, while green, amber, and red carry
machine-state and safety meaning.

One application-level theme is implemented in `UiTheme`. New windows, dialogs,
and plugin panels inherit this theme automatically. Do not add a second
window-level stylesheet.

## Design tokens

The shared palette defines four surface levels (`window`, `surface`, `raised`,
and `input`), two border levels, primary and muted text, one blue accent, and
semantic success, warning, and error colors. Dark, Light, and Auto modes use the
same component geometry and only replace these tokens.

## Component rules

- English is the sole language for application-authored labels, statuses,
  tooltips, errors, examples and shipped Help. Preserve user-authored cell names,
  labels and programs as entered; do not translate stored user content.
- Prefer one or two words per control. Keep the action and its target clear in
  context; retain units and distinctions such as Logic preview versus physical
  simulation. Put details in tooltips and Help. Do not abbreviate into ambiguity
  or hide required errors, fault causes or safety instructions.
- Keep visible text minimal: short functional labels, units and actionable
  status only. Put usage instructions in tooltips or Help, not permanent
  explanatory paragraphs. Do not remove critical fault or safety warnings.
- Use layouts rather than fixed coordinates. Use 6 px spacing for compact tool
  rows, 8 px for normal forms, and 12 px between major sections.
- Use the application font for controls and labels. Reserve a monospace font for
  G-Script, logs, variable values, and protocol data.
- Let standard buttons, inputs, tabs, views, headers, scrollbars, and splitters
  inherit `UiTheme`. Do not restyle them in `.ui` files.
- Use a widget property for a semantic variation instead of a color stylesheet.
  Supported examples are `navigationSelected`, `statusRole` (`success`,
  `warning`, `danger`, or `info`), `controlRole` (`primary`, `success`,
  `warning`, `danger`, or `quiet`), `settingsLabel`, and `previewField`.
- Keep safety actions recognizable: start is success, stop/reset is error,
  restore is warning, and the primary commit action uses the accent color.
- Every icon-only control needs a tooltip and an accessible name.
- Controls must remain readable in normal, hover, focus, pressed, checked, and
  disabled states in both Dark and Light themes.
- Standard buttons and single-line inputs have a 30 logical-pixel baseline;
  text, fonts, and layouts may increase it. Do not add a smaller fixed height.
  Icon-only controls use `iconOnly=true` with at least 30 x 30 logical pixels.
- Jogging is a separate component: step buttons are 48 x 48 and continuous
  motion strips keep their narrow hit regions. Do not apply toolbar padding to
  `Func=Jogging` controls or change their motion signal bindings during styling.
- Navigation artwork is monochrome and follows the palette, including selected
  and disabled states. Preserve colors in domain-specific camera/robot artwork.
- Checkboxes, mixed-state checkboxes, radio buttons, combo arrows, and spin-box
  arrows have explicit theme resources. Always test their checked/unchecked
  states after changing global styles.
- `UiTheme::prepareForm()` removes legacy Designer styles and normalizes old
  control/layout height limits. Only pass visual canvases as preserved roots;
  preserving an entire control panel will prevent it from following the theme.
- Scrollable forms must derive their minimum height from their layout, not a
  hardcoded 2000/4000 px content height. Text and controls must remain reachable
  by scrolling when the workspace is narrow.
- Prefer `isHidden()` for explicit panel visibility state. `isVisible()` also
  reflects hidden ancestors and can misreport panels in an inactive project tab.
- Collapsible groups use `collapsibleSection=true` and explicit right/down
  chevrons. An unchecked native group indicator can be invisible under a custom
  stylesheet; do not rely on native indicator rendering.
- The Program editor gets the remaining vertical space. Problems, Watch,
  Threads, and Console share the optional **Details** pane. Software cell faults
  remain visible even when Details is closed; G-Script errors open Problems.
- Switching programs retains each in-memory draft; viewing another program or
  refreshing runtime completion keys must not mark a saved workspace dirty.
- Program Files is collapsible and starts hidden when the module is narrow.
  Create groups template, recipe and guided setup entries into one menu; Run and
  Validate must remain visible when the device panel is opened. Opening Files in
  a narrow module collapses the device panel so the explorer remains usable.
- The Robot connection header remains visible above **Control / I/O / Setup**.
  Model/DOF selection belongs in Setup, not in the always-visible header.
- Camera Setup keeps Apply/Discard outside the scrolling form. Its device panel
  starts collapsed unless the user explicitly opened it.
- The compact cell service bar stays visible across module tabs and window
  sizes. Socket shows the actual read-only TCP endpoint with a copy action;
  Web Control opens phone access and network settings. No automatic hide toggle
  or decorative Server action should shift the workspace vertically.
- Every setup detour must have a direct return path. The Workflow control returns
  to an existing guided dialog with its step and measurement drafts preserved;
  refresh camera names and source settings on return.
- Reserve unmodified F8 for controlled cell stop across the main window and its
  dialogs. Resolve the focused dialog's cell before the globally selected cell.
  Detector video stepping uses Ctrl+Right.
- A blocked Start action must show its reason and a concrete next action:
  create, select, or review programs. Do not present an empty program checkbox as
  an available selection.
- Point tools contains manual transform utilities; workflow calibration belongs
  to Automation Setup. Put method explanations in tooltips and the local guide.

## Robot panel

`RobotPanelLayout::setup()` arranges the generated Robot form without creating
device/controller objects or emitting commands. It reuses widget identities and
existing command bindings. Do not reparent individual I/O controls out of their
bank: the runtime resolves input options by `sender()->parent()`.

- **Control:** coordinates with Enter-to-move tooltips, Home, Motor
  hold, Refresh, Copy, XYZ jogging, optional rotary jogging, step size and feed
  rate. XYZ and WUV use separate rows; Step and Speed share one row. Motor hold
  is not an emergency stop. Stop cell remains outside the scrolling pages.
- **I/O:** model-specific output and input banks, expanded on their own page.
  Output changes are immediate. Input options retain their existing M07/M08
  behavior; the UI does not infer firmware timing units.
- **Setup:** Auto scan, Limits, model, controlled axes, acceleration, jerk, start and end speeds.
  Changing configuration or pressing Enter in parameter fields can send commands.

Unsupported rotary coordinates and controls are hidden according to the selected
DOF; rotary jogging is hidden for 3-axis robots. This is a UI affordance, not a
replacement for command validation or hardware safety interlocks.

The Control page fits without scrolling at normal dock sizes. Height-for-width
layouts place XYZ and rotary jogging beside each other when space allows and
wrap on narrow docks. Very narrow or short docks can scroll while Stop stays
visible. The Step selector retains all seven presets and synchronizes with the
original radio controls and motion bindings.
The device dock defaults to 480px (at most half the available width); users can
resize it with the divider. Inactive device pages do not widen the dock.
Keep continuous-jog press/release signals and the 48px step-button / 10px strip
geometry unchanged. Automated tests cover 380/480/720px docks, Dark/Light, 3/6
axes, 550px panel height, child containment, Step synchronization, a cell-scoped
Stop action, and zero command-control activations during layout setup and
tab navigation. Native runtime verification is still required for a release.

## Plugin UI

Plugin panels are children of the host application and inherit the application
theme. A plugin may color domain-specific content such as Blockly blocks or a
camera health indicator, but it should not redefine common Qt controls. Prefer
dynamic properties and object names that the host theme can target.

## Review checklist

1. Test at 100%, 125%, and 150% display scaling.
2. Test Dark and Light, plus Auto on at least one supported operating system.
3. Resize the main window through the 1380 px responsive breakpoint.
4. Verify keyboard focus, tab order, tooltips, and icon-only accessible names.
5. Check that status meaning is not conveyed by color alone.
6. Run `python tools/bootstrap.py build --build-type Release` and the repository
   test suite before submitting a change.

## Automated visual regression checks

Run `python tools/run-tests.py --test ui_theme` for palette contrast, live syntax
theme switching, icon resources, jogging geometry, navigation width, and form
layout checks. See [the test guide](../tests/README.md#ui-regression-checks) for
offscreen preview and scaling commands. Rendered form previews are diagnostic
artifacts, not proof of live device interaction or native window behavior.

The Socket service label opens a compact access dialog (address, LAN interface, mode and access key). Long integration instructions belong in Guide / Help → Socket API. Applying access settings rotates the key and reconnects clients; merely changing module tabs leaves the service bar and listener untouched.
