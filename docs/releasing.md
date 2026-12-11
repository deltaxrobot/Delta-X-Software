# Release process

Public releases are produced only by `.github/workflows/release.yml`. A release
artifact is a clean, traceable output; it is not a copy of a developer's
`release/`, `plugin/`, or `models/` directory.

## Prepare a version

1. Choose a semantic version and update `VERSION.txt`, `version.json`, and the
   changelog. Repository validation checks the other version surfaces.
2. Move relevant `Unreleased` entries under a dated heading such as
   `## [1.4.0] - 2026-09-15`.
3. Run `python tools/check-repository.py`, `python tools/run-tests.py`, and a
   Release build.
4. Record simulator and hardware-in-the-loop status for motion, encoder,
   conveyor, camera, vacuum, and E-stop-related changes. Run the
   [hardware checks](hardware-checks.md) that cover the release's changes.
5. Verify a candidate tag locally:

   ```bash
   python tools/check-release.py --tag v1.4.0
   ```

6. Merge through the protected release branch, then create and push the matching
   `v<version>` tag. The release workflow repeats Windows tests before publishing.
   It builds setup from the same audited package as the portable ZIP, tests
   install, update and uninstall, and checks the digests of all four assets
   against the draft before publishing it as latest. Both Windows packages and
   their SHA-256 sidecars must be present.

If runner setup fails before publishing, fix the workflow on the release
branch and dispatch it with the existing tag as `release_tag`. It checks out
and packages the tagged source rather than moving the tag:

```bash
gh workflow run release.yml --ref Windows-PC -f release_tag=v2.1.1
```

## Windows setup and in-app updates

Use the `DeltaRobotSoftware-<version>-windows-x64-setup.exe` asset when available.
It installs in `%LocalAppData%\Programs\Delta X Software` for the current user,
with a Start menu shortcut and an Apps & features entry. Neither setup nor
normal updates require administrator access. Setup will not overwrite an
existing installation; use the updater instead. Apps & features removes the
current package's unchanged files and retains settings, user files and edited
examples. The portable ZIP still works without setup: extract it to a
writable local folder. Setup does not import an existing portable folder;
portable users can keep updating that folder without reinstalling.

The application checks stable GitHub Releases on startup and every
six hours when automatic updates are enabled. **Help > Check for Updates**
checks immediately. A trusted GitHub download is streamed to the cache and its
download percentage appears in the status bar. Once the size and SHA-256 are
verified, **Install and restart** appears there. If a program is running or a
control device is connected, the status bar explains what to do and enables
installation when the cell is idle. The ready notice stays until installed or
hidden with **×**.
When the app is closed while an update is ready, the close question offers
**Install and restart** if no program is running and no control device is
connected; otherwise it explains what to stop first and offers **Close** only.

Stop programs, put the physical cell in a safe state, and disconnect the
control devices before confirming the restart. The app will not stop or
restart the cell for you. The updater waits for normal shutdown, verifies
the archive again, keeps a backup of the replaced files and reopens Delta X.
Settings, user files and edited example programs are not overwritten. Both
install types download the verified ZIP, not the setup EXE.

Source and developer builds, customized industrial packages, macOS and Linux
are not in-app installation targets. This workflow publishes Windows x64 only.
The 2.1.1 public portable package is the first package with this updater;
older versions need to move to it once before in-app upgrades are available.

## Public artifact boundary

The public Windows package contains the application, Qt/OpenCV/MSVC runtimes,
operator documentation, build metadata, legal notices, and SHA-256 manifests.
It deliberately excludes:

- Basler Pylon and Hikrobot MVS SDK/runtime files;
- the Industrial Camera plugin until redistribution terms are approved;
- neural-network models without recorded provenance;
- tokens, settings, logs, calibration results, and machine/customer data.

UVC cameras and external DXV2 vision remain available without the proprietary
camera plugin. A camera-enabled artifact must be a separately reviewed release
with exact SDK/runtime versions, vendor terms, and hardware validation evidence.

## Failure and rollback

Never replace files attached to an existing version tag. If an artifact is
wrong, mark the release as withdrawn, document the reason, fix the source, and
issue a new patch version. Preserve failed artifact hashes and the incident
record for traceability.

The Windows packager stages a hash-verified uv executable with the model adapter and runtime lockfile. The Mac CMake bundle uses uv from PATH or `DELTA_X_UV_EXECUTABLE`, and stages the verified wheel when uv is unavailable. Cross-builds should supply uv for the target architecture. Python with pip is required on the build machine for wheel staging. The installed app prepares its own inference environment on first use.
