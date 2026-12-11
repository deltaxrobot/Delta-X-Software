#!/usr/bin/env python3
"""Unit tests for the cross-platform bootstrap helper."""

from __future__ import annotations

from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock


TOOLS_DIR = Path(__file__).resolve().parents[2] / "tools"
sys.path.insert(0, str(TOOLS_DIR))

import bootstrap  # noqa: E402


class BootstrapTests(unittest.TestCase):
    def test_parse_version_accepts_tool_output(self) -> None:
        self.assertEqual(bootstrap.parse_version("cmake version 3.28.3"), (3, 28, 3))
        self.assertEqual(bootstrap.parse_version("QMake version 3.1\nUsing Qt version 6.8.3"), (3, 1, 0))

    def test_version_comparison_normalizes_width(self) -> None:
        self.assertTrue(bootstrap.version_at_least((6, 2), (6, 2, 0)))
        self.assertTrue(bootstrap.version_at_least((6, 10, 1), (6, 2, 0)))
        self.assertFalse(bootstrap.version_at_least((6, 1, 9), (6, 2, 0)))

    def test_default_build_directory_is_out_of_source(self) -> None:
        root = Path("/source")
        self.assertEqual(
            bootstrap.default_build_dir(root, "Release"),
            root / "build/bootstrap-release",
        )

    def test_dependency_hint_is_actionable(self) -> None:
        hint = bootstrap.dependency_hint()
        self.assertIn("Qt", hint)
        self.assertTrue("install" in hint.lower() or "Visual Studio" in hint)

    def find_homebrew_opencv(self, installed: dict[str, str]):
        with tempfile.TemporaryDirectory() as directory:
            prefixes = {}
            for formula, version in installed.items():
                prefix = Path(directory) / formula
                config = prefix / f"lib/cmake/opencv{version[0]}"
                config.mkdir(parents=True)
                (config / "OpenCVConfig.cmake").write_text("# config\n", encoding="utf-8")
                (config / "OpenCVConfig-version.cmake").write_text(
                    f'set(OpenCV_VERSION {version})\n', encoding="utf-8")
                prefixes[formula] = prefix

            def brew(command: list[str], env=None):
                prefix = prefixes.get(command[-1]) if command[:2] == ["brew", "--prefix"] else None
                return subprocess.CompletedProcess(command, 0 if prefix else 1,
                                                   f"{prefix}\n" if prefix else "", "")

            with mock.patch.object(bootstrap.sys, "platform", "darwin"), \
                    mock.patch.object(bootstrap.os, "name", "posix"), \
                    mock.patch.dict(bootstrap.os.environ, {}, clear=False), \
                    mock.patch.object(bootstrap, "executable",
                                      lambda name, env=None: f"/bin/{name}" if name == "brew" else None), \
                    mock.patch.object(bootstrap, "capture", brew):
                bootstrap.os.environ.pop("OpenCV_DIR", None)
                found = bootstrap.find_opencv(None, Path(directory))
                return found, {formula: prefix.resolve() for formula, prefix in prefixes.items()}

    def test_homebrew_opencv_5_is_preferred_over_opencv_4(self) -> None:
        found, prefixes = self.find_homebrew_opencv({"opencv@4": "4.13.0", "opencv": "5.1.0"})
        self.assertIsNotNone(found)
        self.assertEqual(found.version[0], 5)
        self.assertIn(prefixes["opencv"], found.cmake_dir.parents)

    def test_homebrew_opencv_4_alone_is_still_found(self) -> None:
        found, prefixes = self.find_homebrew_opencv({"opencv@4": "4.13.0"})
        self.assertIsNotNone(found)
        self.assertEqual(found.version[0], 4)
        self.assertIn(prefixes["opencv@4"], found.cmake_dir.parents)

    def test_pkg_config_opencv5_is_found(self) -> None:
        def pkg_config(command: list[str], env=None):
            found = command[-1] == "opencv5"
            return subprocess.CompletedProcess(command, 0 if found else 1,
                                               "5.1.0\n" if found else "", "")

        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(bootstrap.sys, "platform", "linux"), \
                mock.patch.object(bootstrap.os, "name", "posix"), \
                mock.patch.dict(bootstrap.os.environ, {}, clear=False), \
                mock.patch.object(bootstrap, "executable",
                                  lambda name, env=None: "/bin/pkg-config" if name == "pkg-config" else None), \
                mock.patch.object(bootstrap, "capture", pkg_config):
            bootstrap.os.environ.pop("OpenCV_DIR", None)
            found = bootstrap.find_opencv(None, Path(directory))
        self.assertIsNotNone(found)
        self.assertEqual(found.version[0], 5)
        self.assertEqual(found.description, "pkg-config:opencv5")


if __name__ == "__main__":
    unittest.main()
