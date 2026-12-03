"""Install the exact release candidate without running Delta X or opening hardware."""

from __future__ import annotations

import base64
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from zipfile import ZipFile

from test_desktop_update import HELPER, digest, package

if os.name == "nt":
    import winreg


@unittest.skipUnless(os.name == "nt" and os.getenv("DELTAX_SETUP_TEST_EXE"),
                     "Requires the Windows release installer and clean runner account")
class WindowsInstallerTest(unittest.TestCase):
    def test_install_update_uninstall(self) -> None:
        setup = Path(os.environ["DELTAX_SETUP_TEST_EXE"]).resolve(strict=True)
        payload = Path(os.environ["DELTAX_SETUP_TEST_PAYLOAD"]).resolve(strict=True)
        programs = Path(os.environ["LOCALAPPDATA"]) / "Programs"
        install = programs / "Delta X Software"
        shortcut = (Path(os.environ["APPDATA"]) /
                    "Microsoft/Windows/Start Menu/Programs/Delta X Software.lnk")
        key = r"Software\Microsoft\Windows\CurrentVersion\Uninstall\DeltaXSoftware"
        access = winreg.KEY_READ | winreg.KEY_WOW64_64KEY
        self.assertFalse(install.exists(), "Use a Windows test account without an existing installation")
        self.assertFalse(shortcut.exists(), "Refusing to overwrite an existing shortcut")
        with self.assertRaises(FileNotFoundError):
            winreg.OpenKey(winreg.HKEY_CURRENT_USER, key, access=access)

        def invoke(command: str, **kwargs) -> subprocess.CompletedProcess:
            return subprocess.run(command, capture_output=True, timeout=180, **kwargs)

        old_version = (payload / "VERSION.txt").read_text().strip()
        major, minor, patch = map(int, old_version.split("."))
        next_version = f"{major}.{minor}.{patch + 1}"
        outcome = invoke(f'"{setup}" /S')
        self.assertEqual(outcome.returncode, 0)
        self.assertTrue(shortcut.is_file())
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key, access=access) as reg:
            self.assertEqual(Path(winreg.QueryValueEx(reg, "InstallLocation")[0]), install)
            self.assertEqual(winreg.QueryValueEx(reg, "DisplayVersion")[0], old_version)
        for source in payload.rglob("*"):
            if source.is_file():
                target = install / source.relative_to(payload)
                self.assertEqual(digest(target.read_bytes()), digest(source.read_bytes()), str(target))
        self.assertNotEqual(invoke(f'"{setup}" /S').returncode, 0)

        settings = install / "settings.ini"
        edited_sample = install / "gcode/README.txt"
        settings.write_bytes(b"operator preferences")
        edited_sample.write_bytes(b"modified by operator")
        with tempfile.TemporaryDirectory() as temp:
            scratch = Path(temp)
            uninstaller = scratch / "uninstall.exe"
            shutil.copyfile(install / "UninstallDeltaX.exe", uninstaller)
            uninstall = f'"{uninstaller}" /S _?={install}'
            with (install / ".deltax-update.lock").open("wb"):
                self.assertNotEqual(invoke(uninstall).returncode, 0)

            update = scratch / "update.zip"
            with ZipFile(update, "w") as archive:
                for name, data in package(next_version, **{
                    "added-by-update.dll": b"new runtime asset",
                    "gcode/README.txt": b"new default",
                }).items():
                    archive.writestr(name, data)
            result_file = scratch / "result.txt"
            env = {
                **os.environ,
                "DELTAX_UPDATE_ROOT": str(install),
                "DELTAX_UPDATE_ARCHIVE": str(update),
                "DELTAX_UPDATE_PID": "2147483647",
                "DELTAX_UPDATE_SHA256": digest(update.read_bytes()),
                "DELTAX_UPDATE_FROM": old_version,
                "DELTAX_UPDATE_TO": next_version,
                "DELTAX_UPDATE_RESULT": str(result_file),
            }
            shell = Path(os.environ["SystemRoot"]) / "System32/WindowsPowerShell/v1.0/powershell.exe"
            script = "function Start-Process { param($FilePath, $WorkingDirectory) }\n"
            script += HELPER.read_text(encoding="utf-8")
            encoded = base64.b64encode(script.encode("utf-16-le")).decode("ascii")
            outcome = invoke(f'"{shell}" -NoProfile -NonInteractive -EncodedCommand {encoded}', env=env)
            self.assertEqual(outcome.returncode, 0, result_file.read_text() if result_file.exists() else outcome.stderr)
            self.assertTrue((install / "added-by-update.dll").is_file())
            self.assertEqual((install / "VERSION.txt").read_text().strip(), next_version)
            with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key, access=access) as reg:
                self.assertEqual(winreg.QueryValueEx(reg, "DisplayVersion")[0], next_version)
            outcome = invoke(uninstall)
            log = install / "UninstallDeltaX.log"
            self.assertEqual(outcome.returncode, 0, log.read_text(errors="replace") if log.exists() else outcome.stderr)
            self.assertFalse((install / "added-by-update.dll").exists())

            self.assertEqual(invoke(f'"{setup}" /S').returncode, 0, "Reinstall with retained user data")
            self.assertEqual((install / "VERSION.txt").read_text().strip(), old_version)
            self.assertEqual(settings.read_bytes(), b"operator preferences")
            self.assertEqual(edited_sample.read_bytes(), b"modified by operator")
            shutil.copyfile(install / "UninstallDeltaX.exe", uninstaller)
            outcome = invoke(uninstall)
            self.assertEqual(outcome.returncode, 0, log.read_text(errors="replace") if log.exists() else outcome.stderr)

        with self.assertRaises(FileNotFoundError):
            winreg.OpenKey(winreg.HKEY_CURRENT_USER, key, access=access)
        self.assertFalse(shortcut.exists())
        self.assertFalse((install / "DeltaRobotSoftware.exe").exists())
        self.assertFalse((install / "UninstallDeltaX.exe").exists())
        self.assertEqual(settings.read_bytes(), b"operator preferences")
        self.assertEqual(edited_sample.read_bytes(), b"modified by operator")
        self.assertEqual(install.resolve(), programs.resolve() / "Delta X Software")
        shutil.rmtree(install)
