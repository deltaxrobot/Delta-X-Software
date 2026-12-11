"""Exercise the Windows installer with disposable portable packages."""

from __future__ import annotations

import base64
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from zipfile import ZipFile


ROOT = Path(__file__).resolve().parents[2]
HELPER = ROOT / "tools" / "apply-desktop-update.ps1"


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def package(version: str, **extras: bytes) -> dict[str, bytes]:
    contents = {
        "DeltaRobotSoftware.exe": f"app-{version}".encode(),
        "delta-x-cli.exe": f"cli-{version}".encode(),
        "VERSION.txt": version.encode(),
        "BUILD-METADATA.json": json.dumps(
            {
                "application": "Delta X Software",
                "version": version,
                "sourceDirty": False,
                "industrialCameraPluginIncluded": False,
            }
        ).encode(),
        "gcode/sample.gcode": f"sample-{version}".encode(),
        **extras,
    }
    contents["SHA256SUMS.txt"] = "".join(
        f"{digest(data)}  {name}\n" for name, data in contents.items()
    ).encode("ascii")
    return contents


@unittest.skipUnless(os.name == "nt", "Uses Windows PowerShell and file locks")
class DesktopUpdateTest(unittest.TestCase):
    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.base = Path(temporary.name)
        self.install = self.base / "installation folder"
        self.old = package("2.1.0", **{"aaa.txt": b"old", "obsolete.dll": b"obsolete"})
        self.new = package("2.1.1", **{"aaa.txt": b"new", "zzz.dll": b"new"})
        for name, data in self.old.items():
            f = self.install / name
            f.parent.mkdir(parents=True, exist_ok=True)
            f.write_bytes(data)

    def invoke(self, *, tamper: bool = False, extra_path: str = "", lock: str = "") -> int:
        update = self.base / "update.zip"
        with ZipFile(update, "w") as archive:
            for name, data in self.new.items():
                archive.writestr(name, data)
            if extra_path:
                archive.writestr(extra_path, "not permitted")
        environment = {
            **os.environ,
            "DELTAX_UPDATE_ROOT": str(self.install),
            "DELTAX_UPDATE_ARCHIVE": str(update),
            "DELTAX_UPDATE_PID": str(2147483647),
            "DELTAX_UPDATE_SHA256": "0" * 64 if tamper else digest(update.read_bytes()),
            "DELTAX_UPDATE_FROM": "2.1.0",
            "DELTAX_UPDATE_TO": "2.1.1",
            "DELTAX_UPDATE_RESULT": str(self.base / "result.txt"),
            "UPDATE_TEST_HELPER": str(HELPER),
            "UPDATE_TEST_LOCK": str(self.install / lock) if lock else "",
        }
        # Mock only relaunch. The tested script must never start a real process.
        launcher = """
        function Start-Process { param($FilePath, $WorkingDirectory) }
        if ($env:UPDATE_TEST_LOCK) {
            $handle = [IO.File]::Open($env:UPDATE_TEST_LOCK, 'Open', 'Read', 'Read')
        }
        & $env:UPDATE_TEST_HELPER
        """
        shell = Path(os.environ["SystemRoot"]) / "System32/WindowsPowerShell/v1.0/powershell.exe"
        # Invoke the same embedded-command mechanism as the application, rather
        # than depending on policy for executing standalone .ps1 files.
        launcher = launcher.replace("& $env:UPDATE_TEST_HELPER", HELPER.read_text(encoding="utf-8"))
        result = subprocess.run(
            [
                str(shell), "-NoProfile", "-NonInteractive", "-EncodedCommand",
                base64.b64encode(launcher.encode("utf-16-le")).decode("ascii"),
            ],
            env=environment, capture_output=True, timeout=35,
        )
        self.assertTrue((self.base / "result.txt").exists(), result.stderr.decode(errors="replace"))
        return result.returncode

    def test_installs_and_preserves_user_files(self) -> None:
        (self.install / "settings.ini").write_bytes(b"local preferences")
        (self.install / "gcode/sample.gcode").write_bytes(b"user-edited sample")
        code = self.invoke()
        self.assertEqual(code, 0, (self.base / "result.txt").read_text())
        self.assertEqual((self.install / "DeltaRobotSoftware.exe").read_bytes(), b"app-2.1.1")
        self.assertEqual((self.install / "settings.ini").read_bytes(), b"local preferences")
        self.assertEqual((self.install / "gcode/sample.gcode").read_bytes(), b"user-edited sample")
        self.assertFalse((self.install / "obsolete.dll").exists())
        backups = list(self.install.glob(".deltax-update-*/backup/DeltaRobotSoftware.exe"))
        self.assertEqual([path.read_bytes() for path in backups], [b"app-2.1.0"])

    def test_refuses_tampering_and_traversal(self) -> None:
        self.assertNotEqual(self.invoke(tamper=True), 0)
        self.assertNotEqual(self.invoke(extra_path="../malicious.txt"), 0)
        self.assertFalse((self.install / "malicious.txt").exists())
        self.assertEqual((self.install / "DeltaRobotSoftware.exe").read_bytes(), b"app-2.1.0")

    def test_rolls_back_after_file_move_fails(self) -> None:
        self.assertNotEqual(self.invoke(lock="delta-x-cli.exe"), 0)
        for name, data in self.old.items():
            self.assertEqual((self.install / name).read_bytes(), data, name)
        self.assertFalse((self.install / "zzz.dll").exists())


if __name__ == "__main__":
    unittest.main()
