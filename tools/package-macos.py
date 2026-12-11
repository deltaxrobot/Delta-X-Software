#!/usr/bin/env python3
"""Build the public macOS DMG from a configured CMake Release build.

Steps: install the app bundle (the Qt deploy script runs macdeployqt), add the
command-line tool, documentation and legal notices, check that every Mach-O
file depends only on macOS or on files inside the bundle, sign inside-out with
the hardened runtime, optionally notarize and staple, and write the DMG with a
SHA-256 sidecar.

Without --identity the bundle is signed ad hoc. That package is for testing
only: Gatekeeper blocks it on other Macs.

Notarization reads its credentials from the environment, never from the
command line:

    DELTAX_NOTARY_APPLE_ID, DELTAX_NOTARY_PASSWORD, DELTAX_NOTARY_TEAM_ID

or uses a notarytool keychain profile given with --notary-profile.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile
import urllib.request


APP_NAME = "DeltaRobotSoftware.app"
CLI_NAME = "delta-x-cli"
MACHO_MAGICS = {
    b"\xfe\xed\xfa\xce",
    b"\xce\xfa\xed\xfe",
    b"\xfe\xed\xfa\xcf",
    b"\xcf\xfa\xed\xfe",
    b"\xca\xfe\xba\xbe",
    b"\xbe\xba\xfe\xca",
}
SYSTEM_PREFIXES = ("/System/Library/", "/usr/lib/")
BUNDLE_PREFIXES = ("@rpath/", "@executable_path/", "@loader_path/")
NOTARY_VARIABLES = ("DELTAX_NOTARY_APPLE_ID", "DELTAX_NOTARY_PASSWORD", "DELTAX_NOTARY_TEAM_ID")
NOTICE_FILES = (
    "LICENSE",
    "NOTICE",
    "THIRD_PARTY_NOTICES.md",
    "licenses/OpenCV-notice.md",
    "licenses/Qt-runtime-notice.md",
)


def dmg_name(version: str, architecture: str) -> str:
    return f"DeltaRobotSoftware-{version}-macos-{architecture}.dmg"


def parse_otool_dependencies(text: str) -> list[str]:
    """Return the install names listed by `otool -L` for one architecture."""
    dependencies = []
    for line in text.splitlines()[1:]:
        line = line.strip()
        if not line or line.endswith(":"):
            continue
        dependencies.append(line.split(" (compatibility version", 1)[0].strip())
    return dependencies


def classify_dependency(install_name: str) -> str:
    if install_name.startswith(SYSTEM_PREFIXES):
        return "system"
    if install_name.startswith(BUNDLE_PREFIXES):
        return "bundle"
    return "foreign"


def parse_minimum_system(text: str) -> tuple[int, ...] | None:
    """Read the highest `minos` from `otool -l` output."""
    versions = [
        tuple(int(part) for part in match.split("."))
        for match in re.findall(r"^\s*minos\s+([0-9.]+)\s*$", text, re.MULTILINE)
    ]
    return max(versions) if versions else None


def format_version(version: tuple[int, ...]) -> str:
    parts = list(version)
    while len(parts) > 2 and parts[-1] == 0:
        parts.pop()
    if len(parts) == 1:
        parts.append(0)
    return ".".join(str(part) for part in parts)


def signing_order(paths: list[Path]) -> list[Path]:
    """Sign nested code before the code that contains it."""
    return sorted(paths, key=lambda path: (-len(path.parts), str(path)))


def codesign_command(identity: str, target: Path, entitlements: Path | None = None) -> list[str]:
    command = ["codesign", "--force", "--sign", identity, "--options", "runtime"]
    command.append("--timestamp=none" if identity == "-" else "--timestamp")
    if entitlements is not None:
        command.extend(["--entitlements", str(entitlements)])
    command.append(str(target))
    return command


def notary_credentials(environment: dict[str, str], profile: str | None) -> list[str]:
    if profile:
        return ["--keychain-profile", profile]
    missing = [name for name in NOTARY_VARIABLES if not environment.get(name)]
    if missing:
        raise SystemExit("notarization needs " + ", ".join(missing))
    return [
        "--apple-id",
        environment["DELTAX_NOTARY_APPLE_ID"],
        "--password",
        environment["DELTAX_NOTARY_PASSWORD"],
        "--team-id",
        environment["DELTAX_NOTARY_TEAM_ID"],
    ]


def is_macho(path: Path) -> bool:
    if not path.is_file() or path.is_symlink():
        return False
    with path.open("rb") as stream:
        return stream.read(4) in MACHO_MAGICS


def run(command: list[str], **kwargs) -> subprocess.CompletedProcess:
    printable = ["<secret>" if part in _SECRETS else part for part in command]
    print("+ " + " ".join(printable), flush=True)
    return subprocess.run(command, check=True, **kwargs)


_SECRETS: set[str] = set()


def capture(command: list[str]) -> str:
    return subprocess.run(command, check=True, capture_output=True, text=True).stdout


def sha256_of(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def fetch_qt_licenses(root: Path, destination: Path) -> None:
    data = json.loads((root / "config/dependencies.json").read_text(encoding="utf-8"))
    destination.mkdir(parents=True, exist_ok=True)
    for license_entry in data["qt"]["licenses"]:
        target = destination / license_entry["name"]
        expected = license_entry["sha256"].lower()
        if not (target.is_file() and sha256_of(target) == expected):
            with urllib.request.urlopen(license_entry["url"], timeout=60) as response:
                target.write_bytes(response.read())
        actual = sha256_of(target)
        if actual != expected:
            raise SystemExit(f"Qt license digest mismatch for {target.name}: {actual}")


def framework_roots(app: Path) -> list[Path]:
    return sorted(app.glob("Contents/Frameworks/*.framework"))


def macho_files(app: Path) -> list[Path]:
    return sorted(path for path in app.rglob("*") if is_macho(path))


def verify_dependencies(app: Path, files: list[Path]) -> None:
    frameworks = app / "Contents/Frameworks"
    bundled = {path.name for path in frameworks.iterdir()} if frameworks.is_dir() else set()
    problems = []
    for file in files:
        for dependency in parse_otool_dependencies(capture(["otool", "-L", str(file)])):
            kind = classify_dependency(dependency)
            if kind == "foreign":
                problems.append(f"{file.relative_to(app)} -> {dependency}")
            elif dependency.startswith("@rpath/"):
                first = dependency.split("/", 2)[1]
                if first not in bundled and not file.name == first:
                    problems.append(f"{file.relative_to(app)} -> {dependency} (not bundled)")
    if problems:
        raise SystemExit("bundle depends on files outside it:\n  " + "\n  ".join(problems))


def verify_architecture(files: list[Path], architecture: str) -> None:
    missing = [
        str(file) for file in files if architecture not in capture(["lipo", "-archs", str(file)]).split()
    ]
    if missing:
        raise SystemExit(f"{architecture} slice missing in:\n  " + "\n  ".join(missing))


def minimum_system(files: list[Path]) -> str:
    versions = [parse_minimum_system(capture(["otool", "-l", str(file)])) for file in files]
    known = [version for version in versions if version]
    if not known:
        raise SystemExit("no Mach-O file reports a minimum macOS version")
    return format_version(max(known))


def update_info_plist(app: Path, version: str, minimum: str) -> None:
    path = app / "Contents/Info.plist"
    with path.open("rb") as stream:
        info = plistlib.load(stream)
    if info.get("CFBundleShortVersionString") != version:
        raise SystemExit(
            f"bundle version {info.get('CFBundleShortVersionString')!r} is not {version!r}"
        )
    info["LSMinimumSystemVersion"] = minimum
    with path.open("wb") as stream:
        plistlib.dump(info, stream)


def add_command_line_tool(stage: Path, app: Path) -> None:
    source = stage / "bin" / CLI_NAME
    if not source.is_file():
        raise SystemExit(f"{CLI_NAME} was not installed")
    target = app / "Contents/MacOS" / CLI_NAME
    shutil.copy2(source, target)
    rpaths = re.findall(r"^\s*path (.+?) \(offset", capture(["otool", "-l", str(target)]), re.MULTILINE)
    for rpath in rpaths:
        run(["install_name_tool", "-delete_rpath", rpath, str(target)])
    run(["install_name_tool", "-add_rpath", "@executable_path/../Frameworks", str(target)])


def add_resources(root: Path, stage: Path, app: Path, opencv_license: Path, qt_licenses: Path) -> None:
    resources = app / "Contents/Resources"
    shared = stage / "share/DeltaXSoftware"
    if shared.is_dir():
        shutil.copytree(shared, resources / "DeltaXSoftware", dirs_exist_ok=True)
    licenses = resources / "licenses"
    licenses.mkdir(parents=True, exist_ok=True)
    for relative in NOTICE_FILES:
        shutil.copy2(root / relative, licenses / Path(relative).name)
    shutil.copy2(opencv_license, licenses / "OpenCV-LICENSE")
    qt_target = licenses / "Qt"
    qt_target.mkdir(exist_ok=True)
    for license_file in qt_licenses.iterdir():
        shutil.copy2(license_file, qt_target / license_file.name)


def sign_bundle(app: Path, identity: str, entitlements: Path, keychain: str | None) -> None:
    extra = ["--keychain", keychain] if keychain else []
    frameworks = framework_roots(app)
    loose = [
        path
        for path in macho_files(app)
        if not any(framework in path.parents for framework in frameworks)
        and path != app / "Contents/MacOS" / app.stem
    ]
    for target in signing_order(loose) + frameworks:
        command = codesign_command(identity, target)
        run(command[:1] + extra + command[1:])
    command = codesign_command(identity, app, entitlements)
    run(command[:1] + extra + command[1:])
    run(["codesign", "--verify", "--deep", "--strict", "--verbose=2", str(app)])


def notarize(target: Path, credentials: list[str]) -> None:
    with tempfile.TemporaryDirectory() as temporary:
        submission = target
        if target.suffix == ".app":
            submission = Path(temporary) / (target.stem + ".zip")
            run(["ditto", "-c", "-k", "--keepParent", str(target), str(submission)])
        result = subprocess.run(
            ["xcrun", "notarytool", "submit", str(submission), "--wait", "--output-format", "json"]
            + credentials,
            capture_output=True,
            text=True,
        )
    print(result.stdout, flush=True)
    status = ""
    submission_id = ""
    try:
        parsed = json.loads(result.stdout)
        status = parsed.get("status", "")
        submission_id = parsed.get("id", "")
    except json.JSONDecodeError:
        pass
    if result.returncode != 0 or status != "Accepted":
        if submission_id:
            subprocess.run(["xcrun", "notarytool", "log", submission_id] + credentials)
        raise SystemExit(f"notarization of {target.name} failed: {status or result.stderr.strip()}")
    run(["xcrun", "stapler", "staple", str(target)])
    run(["xcrun", "stapler", "validate", str(target)])


def create_dmg(app: Path, output: Path, version: str) -> None:
    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary) / "dmg"
        root.mkdir()
        run(["ditto", str(app), str(root / app.name)])
        (root / "Applications").symlink_to("/Applications")
        if output.exists():
            output.unlink()
        run(
            [
                "hdiutil",
                "create",
                "-volname",
                f"Delta X Software {version}",
                "-srcfolder",
                str(root),
                "-fs",
                "HFS+",
                "-format",
                "UDZO",
                "-ov",
                str(output),
            ]
        )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build-dir", type=Path, required=True, help="Configured and built CMake directory")
    parser.add_argument("--output-dir", type=Path, required=True)
    parser.add_argument("--opencv-license", type=Path, required=True, help="LICENSE of the bundled OpenCV")
    parser.add_argument("--architecture", default="arm64")
    parser.add_argument("--identity", default="-", help="Developer ID Application identity; '-' signs ad hoc")
    parser.add_argument("--keychain", help="Keychain that holds the identity")
    parser.add_argument("--notarize", action="store_true")
    parser.add_argument("--notary-profile", help="notarytool keychain profile name")
    args = parser.parse_args()
    if sys.platform != "darwin":
        raise SystemExit("the macOS package is built on macOS")
    if args.notarize and args.identity == "-":
        raise SystemExit("notarization needs a Developer ID identity")

    root = Path(__file__).resolve().parents[1]
    version = (root / "VERSION.txt").read_text(encoding="utf-8").strip()
    credentials = notary_credentials(dict(os.environ), args.notary_profile) if args.notarize else []
    _SECRETS.update(os.environ[name] for name in NOTARY_VARIABLES if os.environ.get(name))

    output = args.output_dir.resolve()
    stage = output / "macos-stage"
    if stage.exists():
        shutil.rmtree(stage)
    run(["cmake", "--install", str(args.build_dir.resolve()), "--prefix", str(stage)])
    app = stage / APP_NAME
    if not app.is_dir():
        raise SystemExit(f"{APP_NAME} was not installed")

    qt_licenses = output / "qt-licenses"
    fetch_qt_licenses(root, qt_licenses)
    add_command_line_tool(stage, app)
    add_resources(root, stage, app, args.opencv_license.resolve(), qt_licenses)

    files = macho_files(app)
    verify_dependencies(app, files)
    verify_architecture(files, args.architecture)
    minimum = minimum_system(files)
    update_info_plist(app, version, minimum)
    print(f"Minimum macOS: {minimum}", flush=True)

    sign_bundle(app, args.identity, root / "resources/macos/DeltaRobotSoftware.entitlements", args.keychain)
    if args.notarize:
        notarize(app, credentials)

    dmg = output / dmg_name(version, args.architecture)
    create_dmg(app, dmg, version)
    if args.identity != "-":
        extra = ["--keychain", args.keychain] if args.keychain else []
        run(["codesign", "--force", "--timestamp", "--sign", args.identity] + extra + [str(dmg)])
    if args.notarize:
        notarize(dmg, credentials)

    sidecar = dmg.with_name(dmg.name + ".sha256")
    sidecar.write_text(f"{sha256_of(dmg)}  {dmg.name}\n", encoding="ascii")
    print(f"Package: {dmg}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
