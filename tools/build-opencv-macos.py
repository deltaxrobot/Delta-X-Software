#!/usr/bin/env python3
"""Build the pinned OpenCV used by the public macOS package.

The public macOS package links a static OpenCV built from the source archive
pinned in config/dependencies.json. Only the modules the application uses are
built. FFmpeg, GStreamer and other optional system libraries are disabled, so
the package carries no GPL code and no Homebrew or Conda runtime. Video capture
uses AVFoundation, which is part of macOS.

The script prints the directory that contains OpenCVConfig.cmake.
"""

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


# Modules the application includes. highgui pulls in nothing beyond Cocoa on
# macOS; videoio uses AVFoundation only; dnn uses OpenCV's bundled protobuf.
MODULES = (
    "core",
    "imgproc",
    "imgcodecs",
    "videoio",
    "highgui",
    "calib3d",
    "features2d",
    "flann",
    "objdetect",
    "video",
    "dnn",
)

# Every optional dependency is named so a runner image that happens to carry a
# library cannot change what ends up in the package.
FIXED_OPTIONS = {
    "BUILD_SHARED_LIBS": "OFF",
    "BUILD_LIST": ",".join(MODULES),
    "BUILD_TESTS": "OFF",
    "BUILD_PERF_TESTS": "OFF",
    "BUILD_EXAMPLES": "OFF",
    "BUILD_DOCS": "OFF",
    "BUILD_opencv_apps": "OFF",
    "BUILD_opencv_python2": "OFF",
    "BUILD_opencv_python3": "OFF",
    "BUILD_JAVA": "OFF",
    "BUILD_ZLIB": "ON",
    "BUILD_PNG": "ON",
    "BUILD_JPEG": "ON",
    "BUILD_TIFF": "ON",
    "BUILD_WEBP": "ON",
    "BUILD_OPENJPEG": "ON",
    "WITH_FFMPEG": "OFF",
    "WITH_GSTREAMER": "OFF",
    "WITH_AVFOUNDATION": "ON",
    "WITH_OPENEXR": "OFF",
    "WITH_IMGCODEC_HDR": "ON",
    "WITH_JASPER": "OFF",
    "WITH_OPENJPEG": "ON",
    "WITH_TIFF": "ON",
    "WITH_WEBP": "ON",
    "WITH_PNG": "ON",
    "WITH_JPEG": "ON",
    "WITH_PROTOBUF": "ON",
    "BUILD_PROTOBUF": "ON",
    "WITH_EIGEN": "OFF",
    "WITH_TBB": "OFF",
    "WITH_OPENMP": "OFF",
    "WITH_IPP": "OFF",
    "WITH_ITT": "OFF",
    "WITH_LAPACK": "OFF",
    "WITH_OPENCL": "OFF",
    "WITH_VTK": "OFF",
    "WITH_QT": "OFF",
    "WITH_GTK": "OFF",
    "WITH_1394": "OFF",
    "WITH_ADE": "OFF",
    "WITH_QUIRC": "ON",
    "OPENCV_GENERATE_PKGCONFIG": "OFF",
    "CMAKE_BUILD_TYPE": "Release",
}


def load_pin(root: Path) -> dict[str, str]:
    data = json.loads((root / "config/dependencies.json").read_text(encoding="utf-8"))
    opencv = data["opencv"]
    macos = opencv["macos"]
    return {
        "version": opencv["version"],
        "url": macos["url"],
        "sha256": macos["sha256"].lower(),
        "deploymentTarget": macos["deploymentTarget"],
        "architecture": macos["architecture"],
    }


def build_identity(pin: dict[str, str]) -> str:
    """Return a stable digest of everything that changes the built libraries."""
    payload = json.dumps(
        {"pin": pin, "modules": MODULES, "options": FIXED_OPTIONS},
        sort_keys=True,
    )
    return hashlib.sha256(payload.encode("utf-8")).hexdigest()


def cmake_arguments(source: Path, build: Path, prefix: Path, pin: dict[str, str]) -> list[str]:
    arguments = ["cmake", "-S", str(source), "-B", str(build), "-G", "Ninja"]
    options = dict(FIXED_OPTIONS)
    options["CMAKE_INSTALL_PREFIX"] = str(prefix)
    options["CMAKE_OSX_DEPLOYMENT_TARGET"] = pin["deploymentTarget"]
    options["CMAKE_OSX_ARCHITECTURES"] = pin["architecture"]
    arguments.extend(f"-D{key}={value}" for key, value in sorted(options.items()))
    return arguments


def sha256_of(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def download(url: str, target: Path, expected: str) -> None:
    if target.is_file() and sha256_of(target) == expected:
        return
    target.parent.mkdir(parents=True, exist_ok=True)
    partial = target.with_suffix(target.suffix + ".partial")
    with urllib.request.urlopen(url, timeout=120) as response, partial.open("wb") as out:
        shutil.copyfileobj(response, out)
    actual = sha256_of(partial)
    if actual != expected:
        partial.unlink()
        raise SystemExit(f"OpenCV source digest mismatch: expected {expected}, got {actual}")
    partial.replace(target)


def extract(archive: Path, destination: Path) -> Path:
    if destination.exists():
        shutil.rmtree(destination)
    destination.mkdir(parents=True)
    with tarfile.open(archive, "r:gz") as tar:
        tar.extractall(destination, filter="data")
    roots = [path for path in destination.iterdir() if path.is_dir()]
    if len(roots) != 1:
        raise SystemExit(f"unexpected OpenCV archive layout in {archive}")
    return roots[0]


def config_directory(prefix: Path) -> Path:
    return prefix / "lib/cmake/opencv4"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prefix", type=Path, required=True, help="Install prefix")
    parser.add_argument("--work", type=Path, required=True, help="Download and build directory")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    args = parser.parse_args()
    if sys.platform != "darwin":
        raise SystemExit("this script builds the macOS package dependency only")

    root = Path(__file__).resolve().parents[1]
    pin = load_pin(root)
    identity = build_identity(pin)
    prefix = args.prefix.resolve()
    stamp = prefix / "DELTA-X-BUILD-IDENTITY"
    if stamp.is_file() and stamp.read_text(encoding="utf-8").strip() == identity:
        print(config_directory(prefix))
        return 0

    work = args.work.resolve()
    archive = work / f"opencv-{pin['version']}.tar.gz"
    download(pin["url"], archive, pin["sha256"])
    source = extract(archive, work / "opencv-source")
    build = work / "opencv-build"
    if build.exists():
        shutil.rmtree(build)
    if prefix.exists():
        shutil.rmtree(prefix)

    subprocess.run(cmake_arguments(source, build, prefix, pin), check=True, stdout=sys.stderr)
    subprocess.run(
        ["cmake", "--build", str(build), "--parallel", str(args.jobs)],
        check=True,
        stdout=sys.stderr,
    )
    subprocess.run(["cmake", "--install", str(build)], check=True, stdout=sys.stderr)
    shutil.copy2(source / "LICENSE", prefix / "OPENCV-LICENSE")
    stamp.write_text(identity + "\n", encoding="utf-8")
    print(config_directory(prefix))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
