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

The desktop **Auto** setting follows operating-system appearance changes on Qt
6.5 and later when the platform reports a color scheme. Older backends use the
system palette captured at startup. Web Control, Tablet Feeder and Phone Camera
follow the browser's appearance setting, including when a phone and its host
computer use different themes.

## Where each surface gets its appearance

| Surface | Owner | Interaction rule |
| --- | --- | --- |
| Projects, Settings and dialogs | `UiTheme` and the system font | Keep keyboard focus visible and describe icon-only actions. |
| Devices and Manual control | `DevicePillBar`, `RobotPanelLayout` and `UiTheme` | Keep selection and connection state distinct. Online uses a filled circle, offline a ring, connecting an arc and virtual a square. State text is available in each pill's tooltip and accessible name. |
| Program and Variables | `UiTheme`, editor syntax theme and the platform's fixed-width font | Problems, Watch and worker states use semantic foregrounds. Variable names and values inherit the view palette. |
| Vision, calibration and YOLO datasets | Workspace and dialog layouts with `UiTheme` | Reserve room for the image. Scroll long inspectors independently. Name a setup action for the step it opens and a run action for what it starts or stops. |
| Geometry, Drawing and Block Programming | Host theme for controls and canvas chrome | Keep calibrated markers, image masks, block categories and drawing contents distinguishable from control states. |
| Phone controller, feeder and phone camera | `resources/web/control-theme.css` | Share action, focus and state colors. Preserve the camera view and simulated tray materials. Keep **Add parts** and **Shake** in reach in landscape. |

## Component rules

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
  `warning`, `danger`, or `quiet`), `textRole` (`section` or `hint`), and
  `previewField`. Use `UiTheme::statusItem` for semantic table entries so
  existing rows follow live theme changes.
- Blue identifies a primary action or selection. In run controls, green starts
  acquisition and red stops it. Use amber for a recoverable warning and red
  for a failure or permanent deletion. Pair a state color with a visible label
  or a distinct symbol and accessible text.
- Every icon-only control needs a tooltip and an accessible name.
- Controls must remain readable in normal, hover, focus, pressed, checked, and
  disabled states in both Dark and Light themes.
- Standard buttons and single-line inputs have a 30 logical-pixel baseline;
  text, fonts, and layouts may increase it. Do not add a smaller fixed height.
  Icon-only controls use `iconOnly=true` with at least 30 x 30 logical pixels.
- Desktop XYZ jogging uses one 48 × 48 button per direction. Release before
  300 ms for one configured step. Holding starts continuous 1 mm jogging and
  release stops it. The Step selector always shows the operator's setting.
  W/U/V buttons move one angular step per click.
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
- On wide windows the main divider starts at 35% Device (left) and 65%
  Workspace (right). Drag the divider to remember a different proportion across
  launches. Its arrow hides or reopens Device without changing that preference;
  double-click the divider outside the arrow to restore the default. When a
  project opens with a robot selected, **Manual control** is visible even in
  compact windows and while the robot is offline.
- Select a device pill at the top of **Devices** to show its controls directly below.
  Use the arrow keys to switch devices. The row scrolls horizontally when space is
  limited. The **+** button at the right adds devices. Hover over a pill for its
  full name, connection status and G-Script ID. Right-click it or press **Shift+F10**
  for device actions. For jogging, select the robot and open **Manual control → Move robot**.
- Program opens the last readable file opened or saved in this project.
  **New program** is the primary action on the start page and is also visible
  in the editor toolbar. The start page offers **Open program** and
  **Try an example**. The example only calculates a value. Opening or restoring a
  program never runs it; unsaved edits are not restored from disk.
- Collapsible groups use `collapsibleSection=true` and explicit right/down
  chevrons. An unchecked native group indicator can be invisible under a custom
  stylesheet; do not rely on native indicator rendering.
- The Program editor gets the remaining vertical space. Problems, Watch,
  Threads, and Console share the optional **Details** pane. Software cell faults
  remain visible even when Details is closed; G-Script errors open Problems.
- The Robot connection header remains visible above **Control / I/O / Setup**.
  Model/DOF selection belongs in Setup, not in the always-visible header.

## Activity and Console

The **Activity** row starts collapsed. Click the row to inspect session history,
filter by project or device, or show errors only. Drag the divider to resize
the history. Identical consecutive entries share a count. Scroll up to read
older events and use the new-events button to return to the latest entry.
History retains up to 500 entries for the current session.

**Open device** selects the originating project and device. **Go to line**
opens the originating G-Script worker and focuses the source line. If the
program has changed, the link can follow a uniquely matching line. An
unavailable destination displays an explanation. **Program → Inspect →
Console** provides the device command and reply stream.

## Robot panel

`RobotPanelLayout::setup()` arranges the generated Robot form without creating
device/controller objects or emitting commands. It reuses widget identities and
existing command bindings. Do not reparent individual I/O controls out of their
bank: the runtime resolves input options by `sender()->parent()`.

- **Control:** coordinates with Enter-to-move tooltips, Home, Motor
  hold, Refresh, Copy, XYZ jogging, optional rotary jogging, step size and feed
  rate. Motor hold is not an emergency stop.
- **I/O:** model-specific output and input banks, expanded on their own page.
  Output changes are immediate. Input options retain their existing M07/M08
  behavior; the UI does not infer firmware timing units.
- **Setup:** model, controlled axes, acceleration, jerk, start and end speeds.
  Changing configuration or pressing Enter in parameter fields can send commands.

Unsupported rotary controls are disabled according to the selected DOF; the
rotary jogging row is hidden for 3-axis robots. This is a UI affordance, not a
replacement for command validation or hardware safety interlocks.

The layout uses vertical scrolling on narrow docks, not compressed controls.
Exercise both tap and hold on each XYZ button. Automated tests cover 380/480/720px docks, Dark/Light, 3/6
axes, child containment, and zero command-control activations during setup and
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

The UI suite also rejects local stylesheets in the application's Designer
forms and checks semantic text contrast in both palettes. The CLI integration
suite checks the External Vision error state and that dataset controls remain
reachable at 700 × 460. The socket and phone-camera suites request the shared
stylesheet from each server. Browser layout checks should include portrait jog
controls, the landscape feeder and the phone camera pairing page.
