#!/usr/bin/env python3
"""Stage and verify a local macOS deployment archive, without Developer ID signing."""
from __future__ import annotations
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
SYSTEM = ("/usr/lib/", "/System/Library/")
MAGIC = {b"\xcf\xfa\xed\xfe", b"\xfe\xed\xfa\xcf", b"\xca\xfe\xba\xbe", b"\xbe\xba\xfe\xca"}

def run(args: list[str]) -> str:
    result = subprocess.run(args, check=True, text=True, capture_output=True)
    return result.stdout

def machos(stage: Path) -> list[Path]:
    found = []
    for file in stage.rglob("*"):
        if file.is_file() and not file.is_symlink():
            with file.open("rb") as source:
                if source.read(4) in MAGIC:
                    found.append(file)
    return sorted(found)

def dependencies(file: Path) -> list[str]:
    return list(dict.fromkeys(line.strip().split(" (compatibility", 1)[0]
        for line in run(["otool", "-L", str(file)]).splitlines() if line.startswith("\t")))

def rpaths(file: Path) -> list[str]:
    lines = run(["otool", "-l", str(file)]).splitlines()
    return list(dict.fromkeys(lines[i + 2].strip().split(" (offset", 1)[0].removeprefix("path ")
        for i, line in enumerate(lines) if "cmd LC_RPATH" in line))

def expand(path: str, file: Path, executable: Path) -> Path:
    return Path(path.replace("@loader_path", str(file.parent)).replace("@executable_path", str(executable.parent)))

def resolve(dep: str, file: Path, executable: Path) -> Path | None:
    if dep.startswith(SYSTEM):
        return None  # macOS system libraries may reside only in the dyld shared cache.
    if dep.startswith("@rpath/"):
        suffix = dep.removeprefix("@rpath/")
        for base in rpaths(file) + rpaths(executable):
            candidate = expand(base, file, executable) / suffix
            if candidate.is_file():
                return candidate.resolve()
        return None
    candidate = expand(dep, file, executable)
    return candidate.resolve() if candidate.is_file() else None

def bundle(stage: Path, prefixes: list[Path]) -> dict[str, str]:
    app = stage / "DeltaRobotSoftware.app"
    executable = app / "Contents/MacOS/DeltaRobotSoftware"
    frameworks = app / "Contents/Frameworks"
    origins: dict[str, str] = {}
    # Qt's deploy tool handles its frameworks. Resolve the remaining OpenCV/codec graph.
    pending = machos(stage)
    seen = set()
    while pending:
        file = pending.pop()
        if file in seen:
            continue
        seen.add(file)
        for dep in dependencies(file):
            if dep.startswith(SYSTEM):
                continue
            existing = resolve(dep, file, executable)
            if existing and existing.is_relative_to(stage):
                continue
            name = Path(dep).name
            candidates = ([existing] if existing else []) + [prefix / "lib" / name for prefix in prefixes]
            source = next((candidate.resolve() for candidate in candidates if candidate and candidate.is_file()), None)
            if source is None:
                raise RuntimeError(f"Unresolved runtime dependency: {file.name}: {dep}")
            # Frameworks are handled by macdeployqt; copying one flat would be incorrect.
            if ".framework/" in str(source):
                raise RuntimeError(f"Undeployed framework: {dep}")
            destination = frameworks / name
            if not destination.exists():
                shutil.copy2(source, destination)
                origins[name] = str(source)
                run(["install_name_tool", "-id", "@rpath/" + name, str(destination)])
                pending.append(destination)
            elif name in origins and Path(origins[name]).read_bytes() != source.read_bytes():
                # install_name_tool already changed the copied bytes; compare original origins.
                if Path(origins[name]).resolve() != source.resolve():
                    raise RuntimeError(f"Conflicting runtime library names: {name}")
            if dep != "@rpath/" + name:
                run(["install_name_tool", "-change", dep, "@rpath/" + name, str(file)])
    for file in machos(stage):
        current = rpaths(file)
        for path in current:
            if path.startswith("/") and not path.startswith(SYSTEM):
                run(["install_name_tool", "-delete_rpath", path, str(file)])
        relative = "@loader_path/" + os.path.relpath(frameworks, file.parent)
        if relative not in current:
            run(["install_name_tool", "-add_rpath", relative, str(file)])
    for file in machos(stage):
        for dep in dependencies(file):
            if dep.startswith(SYSTEM):
                continue
            target = resolve(dep, file, executable)
            if target is None or not target.is_relative_to(stage):
                raise RuntimeError(f"Package still needs an external runtime: {file}: {dep}")
    return origins

def licenses(stage: Path, prefixes: list[Path], origins: dict[str, str]) -> list[dict]:
    output = stage / "share/DeltaXSoftware/licenses"
    output.mkdir(parents=True, exist_ok=True)
    config = json.loads((ROOT / "config/dependencies.json").read_text())
    for license in config["qt"]["licenses"]:
        data = urllib.request.urlopen(license["url"], timeout=30).read()
        if hashlib.sha256(data).hexdigest() != license["sha256"]:
            raise RuntimeError("Qt license checksum mismatch")
        (output / license["name"]).write_bytes(data)
    shutil.copy2(ROOT / "licenses/OpenCV-notice.md", output)
    shutil.copy2(ROOT / "licenses/Qt-runtime-notice.md", output)
    # A second verification of an existing stage must retain all non-Qt runtime provenance.
    for file in (stage / "DeltaRobotSoftware.app/Contents/Frameworks").glob("*.dylib"):
        for prefix in prefixes:
            if (prefix / "lib" / file.name).is_file():
                origins.setdefault(file.name, str((prefix / "lib" / file.name).resolve()))
                break
    records = []
    remaining = set(origins)
    for prefix in prefixes:
        for metadata in (prefix / "conda-meta").glob("*.json"):
            package = json.loads(metadata.read_text())
            owned = set(Path(path).name for path in package.get("files", [])) & remaining
            if not owned:
                continue
            name = package["name"] + "-" + package["version"]
            source = Path(package.get("link", {}).get("source", "")) / "info/licenses"
            if source.is_dir():
                shutil.copytree(source, output / name, dirs_exist_ok=True)
            else:
                installed = [prefix / file for file in package.get("files", []) if "license" in file.lower() and (prefix / file).is_file()]
                (output / name).mkdir(exist_ok=True)
                overrides = json.loads((ROOT / "config/runtime-licenses.json").read_text())
                if not installed and name in overrides:
                    provenance = overrides[name]
                    data = urllib.request.urlopen(provenance["url"], timeout=30).read()
                    if hashlib.sha256(data).hexdigest() != provenance["sha256"]:
                        raise RuntimeError("Runtime license checksum mismatch: " + name)
                    (output / name / provenance["name"]).write_bytes(data)
                    (output / name / "NOTICE.txt").write_text(provenance["attribution"] + "\n")
                    (output / name / "source.json").write_text(json.dumps(provenance, indent=2))
                elif not installed:
                    raise RuntimeError(f"Runtime license files unavailable: {name}")
                else:
                    for file in installed:
                        shutil.copy2(file, output / name / file.name)
            records.append({"package": name, "license": package.get("license"), "libraries": sorted(owned),
                            "source": "https://github.com/conda-forge/" + package["name"] + "-feedstock"})
            remaining -= owned
    if remaining:
        # Homebrew keeps upstream notices inside each versioned keg. Record the
        # installed receipt and formula alongside those notices for provenance.
        kegs: dict[Path, set[str]] = {}
        for library in remaining:
            source = Path(origins[library])
            for ancestor in source.parents:
                if ancestor.parent.parent.name == "Cellar":
                    kegs.setdefault(ancestor, set()).add(library)
                    break
        for keg, owned in kegs.items():
            receipt = keg / "INSTALL_RECEIPT.json"
            formula = list((keg / ".brew").glob("*.rb"))
            notices = [file for file in keg.rglob("*") if file.is_file()
                       and file.suffix.lower() not in (".dylib", ".a", ".so")
                       and file.name.lower().startswith(("license", "licence", "copying", "copyright", "notice"))]
            if not receipt.is_file() or not notices:
                raise RuntimeError(f"Homebrew runtime notices unavailable: {keg}; retain upstream license files in the keg")
            destination = output / (keg.parent.name + "-" + keg.name)
            for file in notices + [receipt] + formula:
                target = destination / file.relative_to(keg)
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(file, target)
            records.append({"package": keg.parent.name + "-" + keg.name,
                            "libraries": sorted(owned), "source": "Homebrew installed keg",
                            "notices": [str(file.relative_to(keg)) for file in notices]})
            remaining -= owned
    if remaining:
        raise RuntimeError("Provide runtime license provenance for: " + ", ".join(sorted(remaining)))
    (output / "runtime-inventory.json").write_text(json.dumps(records, indent=2) + "\n")
    return records

def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build/bootstrap-release")
    parser.add_argument("--stage-dir", type=Path, default=ROOT / "dist/macos-local")
    parser.add_argument("--runtime-prefix", type=Path, action="append", default=[])
    parser.add_argument("--existing-stage", action="store_true", help="Verify and complete a previously staged install")
    parser.add_argument("--no-archive", action="store_true")
    args = parser.parse_args()
    if sys.platform != "darwin":
        raise RuntimeError("This packager requires macOS")
    stage = args.stage_dir.resolve()
    if not args.existing_stage:
        if stage.exists():
            raise RuntimeError("Choose an empty staging path or pass --existing-stage")
        run(["cmake", "--install", str(args.build_dir.resolve()), "--prefix", str(stage)])
    prefixes = [path.resolve() for path in args.runtime_prefix]
    if not prefixes:
        cache = (args.build_dir / "CMakeCache.txt").read_text()
        for line in cache.splitlines():
            if line.startswith("OpenCV_DIR:"):
                candidate = Path(line.split("=", 1)[1])
                for ancestor in candidate.parents:
                    if (ancestor / "lib").is_dir():
                        prefixes.append(ancestor); break
    origins = bundle(stage, prefixes)
    records = licenses(stage, prefixes, origins)
    app = stage / "DeltaRobotSoftware.app"
    for file in sorted(machos(stage), key=lambda path: len(path.parts), reverse=True):
        run(["codesign", "--force", "--sign", "-", str(file)])
    run(["codesign", "--force", "--sign", "-", str(app)])
    run(["codesign", "--verify", "--deep", "--strict", str(app)])
    revision = run(["git", "-C", str(ROOT), "rev-parse", "HEAD"]).strip()
    dirty = bool(run(["git", "-C", str(ROOT), "status", "--porcelain"]).strip())
    manifest = {"version": (ROOT / "VERSION.txt").read_text().strip(), "revision": revision,
                "sourceDirty": dirty, "distribution": "local commissioning candidate", "signing": "ad-hoc; not notarized",
                "runtimePackages": records, "files": {}}
    source_hash = hashlib.sha256()
    sources = run(["git", "-C", str(ROOT), "ls-files", "-co", "--exclude-standard", "-z"])
    for name in sorted(set(sources.split("\0")) - {""}):
        file = ROOT / name
        if file.is_file():
            source_hash.update(name.encode() + b"\0" + hashlib.sha256(file.read_bytes()).digest())
    manifest["sourceTreeSha256"] = source_hash.hexdigest()
    for file in sorted(stage.rglob("*")):
        if file.is_file() and file.name != "deployment-manifest.json":
            manifest["files"][str(file.relative_to(stage))] = hashlib.sha256(file.read_bytes()).hexdigest()
    (stage / "deployment-manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    # A checksum/signature check cannot replace a real loader invocation.
    clean = {key: value for key, value in os.environ.items() if not key.startswith(("DYLD_", "QT_"))}
    clean["PATH"] = "/usr/bin:/bin:/usr/sbin:/sbin"
    subprocess.run([str(stage / "bin/delta-x-cli"), "--help"], env=clean, capture_output=True, check=True)
    smoke = subprocess.run([str(app / "Contents/MacOS/DeltaRobotSoftware"), "--deployment-check"],
                           env=clean, capture_output=True, text=True, check=True, timeout=30)
    if '"deploymentCheck":true' not in smoke.stdout:
        raise RuntimeError("The installed application did not pass its deployment check")
    (stage / "deployment-check.json").write_text(smoke.stdout)
    manifest["checks"] = {"runtimeDependencies": True, "adHocSignature": True, "cliStartup": True,
                          "isolatedGuiAndGScript": True, "hardwareCommands": 0}
    manifest["files"]["deployment-check.json"] = hashlib.sha256(smoke.stdout.encode()).hexdigest()
    (stage / "deployment-manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    if not args.no_archive:
        archive = stage.parent / (stage.name + ".tar.gz")
        with tarfile.open(archive, "w:gz") as output:
            output.add(stage, arcname=stage.name)
        (archive.parent / (archive.name + ".sha256")).write_text(hashlib.sha256(archive.read_bytes()).hexdigest() + "  " + archive.name + "\n")
        print(archive)
        image = stage.parent / (stage.name + ".dmg")
        run(["hdiutil", "create", "-ov", "-volname", "Delta X Software", "-srcfolder", str(stage), "-format", "UDZO", str(image)])
        (image.parent / (image.name + ".sha256")).write_text(hashlib.sha256(image.read_bytes()).hexdigest() + "  " + image.name + "\n")
        print(image)
    print(f"Verified {len(machos(stage))} Mach-O binaries; {len(records)} runtime packages; local archive ready")
    return 0

if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        print(f"Packaging failed: {error}", file=sys.stderr)
        if isinstance(error, subprocess.CalledProcessError) and error.stderr:
            print(error.stderr, file=sys.stderr)
        raise SystemExit(1)
