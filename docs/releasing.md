# Release process

Public releases are produced only by `.github/workflows/release.yml`. A release
artifact is a clean, traceable output; it is not a copy of a developer's
`release/`, `plugin/`, or `models/` directory.

## Windows 7 portable preview

The optional Windows 7 job in the release workflow promotes a verified ZIP from
the Windows 7 portable workflow. Run the release workflow with only
`windows7_run` to inspect the archive digest and compare static imports
against the Windows 7 SP1 x64 WinExports catalog. The check excludes the
optional Python installer and assumes that Universal CRT is present. Tag the verified build commit as `win7-<version>-preview.<run_number>`
and push that tag. Supply the successful run ID and the locally computed ZIP SHA-256 in
`windows7_run` and `windows7_sha256`. Leave `release_tag` blank. The preview
has a separate tag and never becomes the latest stable release. See the
[compatibility notes](windows7.md) for limitations.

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
   install, update and uninstall, and checks the digests of every asset
   against the draft before publishing it as latest. Both Windows packages and
   their SHA-256 sidecars must be present. The notarized macOS DMG and its
   sidecar are added when the macOS job succeeds; see [macOS package](#macos-package).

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
are not in-app installation targets. macOS users download each new DMG
themselves. Linux has no public package.
The 2.1.1 public portable package is the first package with this updater;
older versions need to move to it once before in-app upgrades are available.

## macOS package

The `macos-release` job builds `DeltaRobotSoftware-<version>-macos-arm64.dmg`
for Apple silicon. It runs on its own runner, in parallel with Windows:

1. `tools/build-opencv-macos.py` builds the OpenCV source pinned in
   `config/dependencies.json` as static libraries, with only the modules the
   application uses. FFmpeg and GStreamer are off, so the package carries no
   GPL code; cameras use AVFoundation. The build is cached by the pin.
2. The application is built against Qt 6.10.1 with the deployment target from
   the same pin.
3. `tools/package-macos.py` installs the bundle (the Qt deploy step runs
   `macdeployqt`), adds `delta-x-cli`, documentation and legal notices, and
   fails if any binary depends on a library outside macOS or the bundle. It
   sets `LSMinimumSystemVersion` to the highest minimum of the bundled
   binaries, signs inside-out with the hardened runtime and
   `resources/macos/DeltaRobotSoftware.entitlements`, notarizes and staples
   the app, then signs, notarizes and staples the DMG.
4. The job starts the packaged app for 15 seconds and checks the result with
   `spctl` before the DMG is uploaded.

Signing uses these repository secrets:

| Secret | Contents |
| --- | --- |
| `MACOS_DEVELOPER_ID_P12` | Base64 of the "Developer ID Application" certificate and private key, exported as `.p12` |
| `MACOS_DEVELOPER_ID_P12_PASSWORD` | Password of that `.p12` file |
| `MACOS_NOTARY_APPLE_ID` | Apple ID of a member of the developer team |
| `MACOS_NOTARY_PASSWORD` | App-specific password for that Apple ID |
| `MACOS_NOTARY_TEAM_ID` | Ten-character team ID shown in the certificate name |

Without the certificate secrets the job still builds and tests an ad-hoc
signed DMG as a workflow artifact, and the release is published with the
Windows packages only. If the macOS job fails, the Windows release still
publishes and the run shows a warning; fix the cause and dispatch the
workflow again before the release is published, or ship the DMG in the next
patch version.

To build the same package on a Mac with the identity in your login keychain:

```bash
python3 tools/build-opencv-macos.py --prefix build/dependencies/opencv-macos --work build/downloads
cmake -S . -B build/macos-release -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$HOME/Qt/6.10.1/macos" \
  -DOpenCV_DIR="$PWD/build/dependencies/opencv-macos/lib/cmake/opencv4" \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DDELTAX_MACOS_CODESIGN_IDENTITY=
cmake --build build/macos-release
python3 tools/package-macos.py --build-dir build/macos-release --output-dir dist \
  --opencv-license build/dependencies/opencv-macos/OPENCV-LICENSE \
  --identity "Developer ID Application: <name> (<team>)"
```

Add `--notarize --notary-profile <profile>` to notarize with a profile saved by
`xcrun notarytool store-credentials`.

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
