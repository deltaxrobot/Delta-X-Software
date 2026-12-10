#!/usr/bin/env python3
"""Unit tests for the QtTest result checks and user-data guard in the test runner."""

from __future__ import annotations

import importlib.util
import os
from pathlib import Path
import sys
import tempfile
import unittest


REPO_ROOT = Path(__file__).resolve().parents[2]
RUNNER = REPO_ROOT / "tools/run-tests.py"
spec = importlib.util.spec_from_file_location("run_tests", RUNNER)
run_tests = importlib.util.module_from_spec(spec)
sys.modules[spec.name] = run_tests  # dataclasses look the module up
spec.loader.exec_module(run_tests)


class QtTestTotalsTests(unittest.TestCase):
    def test_a_clean_summary_is_not_a_failure(self) -> None:
        output = "PASS   : T::a()\nTotals: 9 passed, 0 failed, 0 skipped, 0 blacklisted, 368ms\n"
        self.assertEqual(run_tests.failed_qtest_totals(output), [])

    def test_a_forked_childs_failing_summary_is_a_failure(self) -> None:
        # Seen on Ubuntu 22.04 with Qt 6.2: the child of a QProcess received
        # SIGTERM before exec and wrote its own summary ahead of the real one.
        output = (
            "QFATAL : T::stop() Received signal 15\n"
            "FAIL!  : T::stop() Received a fatal error.\n"
            "Totals: 5 passed, 1 failed, 0 skipped, 0 blacklisted, 160ms\n"
            "PASS   : T::stop()\n"
            "Totals: 9 passed, 0 failed, 0 skipped, 0 blacklisted, 368ms\n"
        )
        self.assertEqual(
            run_tests.failed_qtest_totals(output),
            ["Totals: 5 passed, 1 failed, 0 skipped, 0 blacklisted, 160ms"],
        )

    def test_no_summary_is_left_to_the_exit_code(self) -> None:
        self.assertEqual(run_tests.failed_qtest_totals(""), [])


class UserDataGuardTests(unittest.TestCase):
    def setUp(self) -> None:
        self.folder = tempfile.TemporaryDirectory()
        self.root = Path(self.folder.name)
        self.app = self.root / "DeltaXRobotics/DeltaRobotSoftware"
        self.app.mkdir(parents=True)
        (self.app / "settings.ini").write_text("[General]\ntheme=Dark\n", encoding="utf-8")
        self.paths = run_tests.guarded_user_paths([self.root], ["tst_example"])

    def tearDown(self) -> None:
        self.folder.cleanup()

    def changes_after(self, change) -> list[str]:
        before = run_tests.snapshot_user_paths(self.paths)
        change()
        return run_tests.changed_user_paths(before, run_tests.snapshot_user_paths(self.paths))

    def test_an_untouched_tree_has_no_changes(self) -> None:
        self.assertEqual(self.changes_after(lambda: None), [])

    def test_a_rewritten_settings_file_is_a_change(self) -> None:
        settings = self.app / "settings.ini"

        def rewrite() -> None:
            settings.write_text("[General]\ntheme=Dark\nbelt_dataset_1\\x=1\n", encoding="utf-8")
            info = settings.stat()
            os.utime(settings, ns=(info.st_atime_ns, info.st_mtime_ns + 1_000_000_000))

        self.assertEqual(self.changes_after(rewrite), [str(settings)])

    def test_a_suite_folder_or_the_folder_without_organization_is_a_change(self) -> None:
        def write() -> None:
            (self.root / "tst_example").mkdir()
            legacy = self.root / "DeltaRobotSoftware"
            legacy.mkdir()
            (legacy / "settings.ini").write_text("x=1\n", encoding="utf-8")

        self.assertEqual(
            self.changes_after(write),
            sorted([
                str(self.root / "tst_example"),
                str(self.root / "DeltaRobotSoftware"),
                str(self.root / "DeltaRobotSoftware/settings.ini"),
            ]),
        )

    def test_other_application_files_are_not_guarded(self) -> None:
        def log() -> None:
            (self.app / "logs").mkdir()
            (self.app / "logs/app.log").write_text("started\n", encoding="utf-8")

        self.assertEqual(self.changes_after(log), [])

    def test_user_data_roots_follow_the_platform(self) -> None:
        home = Path("/home/operator")
        self.assertEqual(
            run_tests.user_data_roots({"HOME": str(home)}, "darwin"),
            [home / "Library/Application Support", home / "Library/Preferences"],
        )
        self.assertEqual(
            run_tests.user_data_roots({"HOME": str(home)}, "linux"),
            [home / ".local/share", home / ".config"],
        )
        self.assertEqual(
            run_tests.user_data_roots({"APPDATA": r"C:\R", "LOCALAPPDATA": r"C:\L"}, "win32"),
            [Path(r"C:\R"), Path(r"C:\L")],
        )


class SuiteIsolationTests(unittest.TestCase):
    def test_every_suite_includes_the_shared_isolation(self) -> None:
        for project in run_tests.TEST_PROJECTS:
            pro = REPO_ROOT / project.project
            if project.executable_subdir:
                pro = pro.parent / project.executable_subdir / f"{project.executable_subdir}.pro"
            with self.subTest(suite=project.name):
                text = pro.read_text(encoding="utf-8")
                self.assertIn("common/test_isolation.pri", text, f"{pro} must include it")


if __name__ == "__main__":
    unittest.main()
