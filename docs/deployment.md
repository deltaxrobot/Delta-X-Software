# Deployment and commissioning

This repository contains an unreleased local build on top of version 2.0.0.
A local package is a commissioning candidate. Publish only a reviewed revision
with the platform checks and physical acceptance below completed.

## Supported operation

- Multiple robot workers with independent, disjoint workspaces; 3–6 commanded axes.
- XYZ position and individual W/U/V joint angles. Measured serial revolute joint
  geometry supplies tool offsets; arbitrary joint coupling and inverse kinematics
  are not implemented.
- Multiple camera sessions with blob, circle, template and YOLO ONNX detection,
  ROI, planar world mapping, tracking, claims, counting and inspection.
- Stationary trays and conveyor pick/place with measured encoder scale/direction,
  capture timing, world frames, tool offsets, grip I/O and transfer poses.
- Twenty setup recipes generate G-Script programs. Live generated programs require
  complete measured calibration evidence and a matching configuration/source seal.
- Native Blob/QR orientation and QR decoding are available. Other barcode formats,
  OCR and pose/depth 3D still require external processing. Angle/code evidence is
  bound to the claimed object UID.
- Shared overlapping robot workspaces and cross-camera physical-object identity
  fusion are not implemented. Use disjoint workspaces or external arbitration.
- Controlled Stop aborts workers. Intent/outcome checkpoints persist interrupted
  objects, individual tools and named resource ownership. Operate > Recovery requires
  physical reconciliation before a new program run. There is no instruction-stack
  Resume or automatic replay after a power failure.
  The software does not replace the controller's hardware emergency-stop circuit.

## Save and transfer a cell

The Save button immediately commits all open cells, including while a program is running.
It snapshots configuration and editor text without restarting the running program.
The status bar shows Unsaved, Saving, Saved or Save failed. A failed save keeps the
cell/application open. Its menu exports the selected cell as a
`.dxcell` file. Open imports a bundle as a new cell; its menu reopens a closed cell.
Renaming a tab changes its display name; the stable namespace remains unchanged.
Closing a cell preserves its configuration and programs.

A bundle contains persistent scoped variables, worker sources, the saved automation
draft, camera configuration, calibration evidence, templates, referenced ONNX models
and image/video sources. SHA-256 checks cover the entire payload and embedded assets.
Reading validates everything before installing assets or changing variables.
Runtime object snapshots, leases and active workers are not exported. Imports use a
fresh namespace, clear connection state and disarm the automation draft. Opening or
reopening a cell never automatically connects devices or executes programs.

Limits: 16 cameras, 64 program sources, 8 MiB total source, 128 MiB of embedded camera
assets, and a 256 MiB package. Device connection IDs are 0–31 per device type. Normal
command queues allow 64 pending commands per device and 1,024 per cell. Safety stops
remain preemptive when queues are full.

Review explicit old project references in handwritten G-Script. Recreate generated
live programs through Automation Setup after checking the imported configuration.
External Python detectors, plugin binaries, plugin-owned configuration and remotely
hosted assets/services are deployment dependencies; install and verify them separately.
A model's presence/checksum does not verify its output layout, labels or accuracy.

## User data and diagnostics

Settings, programs, cell assets and logs use Qt's per-user AppDataLocation rather than
the installation folder. Programs default to `programs/<cell namespace>/`.
Diagnostics in Program shows workers, queue depth and the current software fault.
Open journal reveals JSONL events for program/cell state changes. Application messages
are recorded separately. Journals rotate at 5 MiB with three retained archives per
scope, and each record is bounded to 8 KiB. The supported settings page exposes theme,
autosave, Python path, editor font, word wrap and tab spacing.

Application preferences use `preferences.ini`; workspace variables, programs, operator
layout and automation drafts use `settings.ini`. Legacy preferences are copied to the
new file while their original sections remain in the workspace file. Legacy native
drafts and operator files are read without modifying their originals. Preferences backup/restore
copies only recognized application preference categories, including when importing an
older mixed INI backup. It never replaces workspace variables.

Every changed atomic commit retains the previous file in `backups/settings` or
`backups/preferences`, with a SHA-256 in its name. Each keeps up to 20 previous versions.
Save > History restores a reviewed workspace version, rebuilding open cells/editors
from that version; pending workers/commands/recovery block this action. Corrupt versions
and unexpected changes by another writer are rejected before replacing active data.
The current on-disk version is backed up before restoring. Unsaved edits are discarded
only after the explicit Restore confirmation. Application preference versions are
available from Settings > Restore.

Workspace history keeps external asset paths, not asset bytes. Keep those files in
place; use a `.dxcell` package to transfer supported models/templates/media. Native
plugin-owned settings remain managed by the plugin system. Recovery/checkpoint files
stay separate from configuration history and are never rolled back with a workspace.

## Build and verify

```sh
python3 tools/bootstrap.py doctor
python3 tools/bootstrap.py build --jobs 3
python3 tools/run-tests.py --jobs 3
python3 tools/check-repository.py
python3 tools/check-english.py
python3 tools/check-release.py
python3 tools/bootstrap.py package
```

ARM macOS builds include `arm_acle.h` for binary Qt kits that require the `__yield`
declaration. Test output identifies optional checks which need a real YOLO model,
an Orange Pi endpoint or a vendor camera plugin. A skip is not physical acceptance.

macOS packaging embeds the CLI in the app and deploys its shared frameworks together
with the block programming plugin. `tools/package-macos.py` stages the package, checks
Mach-O dependencies, includes runtime license evidence, writes a checksum manifest,
and creates a local archive and DMG. Runtime license collection supports Conda package
metadata and Homebrew versioned kegs with retained upstream notices. Packaging fails
when required notices or dependency provenance are missing. The manifest records the
revision, local modification state and a digest of the available source tree.
Developer ID signing/notarization and a clean target-machine
installation test are required for public macOS distribution. Windows/Linux require
successful builds and their respective runtime checks on those platforms.

## Physical acceptance before unattended operation

1. Record firmware, robot models, axes, tool wiring, camera/lens/resolution and the
   encoder source for every cell. Verify positive W/U/V joint direction conventions.
2. Verify controller stop, loss of communication, grip feedback and machine handshakes
   at low speed. Confirm no unexpected command or automatic connection at startup.
3. Teach and independently check frames, planar camera maps at working height, tool
   offsets, encoder scale/direction, latency and pick/place clearance poses.
4. Run every required recipe in Simulation, then a single low-speed live cycle with
   an operator and a known object. Check UID ownership and release, rejected pieces,
   empty/full trays, camera loss, belt stop, missed grip, timeout and retry exhaustion.
5. Confirm multi-robot workspaces are disjoint, or supply external coordination.
   Commission custom machine-dependent workflows separately.
6. Export the accepted cell, retain firmware/model hashes and calibration measurements,
   and document the operator's restart procedure for an interrupted transfer.

Cycle journal records are local, rotated JSONL. `vision.cycle` records claim lifecycle;
`automation.cycle` records generated grip/place checks with `sensor`, `timed` or
`dry-run` evidence and source SHA-256. The rotating journal remains an audit log. Separate checksummed recovery files
record command intent before dispatch and tool outcomes after confirmation. Recovery
never reconstructs physical state or replays a transaction automatically.
