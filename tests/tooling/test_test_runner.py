import argparse
import contextlib
import io
import json
from unittest.mock import patch
import importlib.util
import os
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("test_runner", ROOT / "tools/run-tests.py")
runner = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = runner
SPEC.loader.exec_module(runner)


class RunnerTests(unittest.TestCase):
    def test_hung_executable_fails_and_keeps_diagnostics(self):
        with tempfile.TemporaryDirectory() as directory:
            result = runner.run(
                [sys.executable, "-u", "-c", "import time; print('entered worker'); time.sleep(30)"],
                Path(directory), os.environ.copy(), capture=True, timeout=0.5,
            )
            self.assertEqual(result.returncode, 124)
            self.assertIn("entered worker", result.stdout)
            self.assertIn("exceeded", result.stderr)

    def test_timeout_does_not_hide_success_or_failure(self):
        for exit_code in (0, 3):
            result = runner.run([sys.executable, "-c", f"raise SystemExit({exit_code})"],
                                ROOT, os.environ.copy(), capture=True, timeout=5)
            self.assertEqual(result.returncode, exit_code)

    def test_reports_retain_logs_across_invocations(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            binary = root / "test-binary"
            binary.write_bytes(b"fake test build")
            (root / "include/opencv2").mkdir(parents=True)
            (root / "include/opencv2/core.hpp").touch()
            args = argparse.Namespace(qt_bin=None, opencv_dir=root, opencv_world_version="4130",
                build_root=root, plugin_path=None, require_industrial_plugin=False,
                test=["control_plane"], jobs=1, verbose=False, build_only=False,
                repeat=2, case=[], report=root / "report.json", test_timeout=5)
            def fake_run(command, *unused, **kwargs):
                if "-o" in command:
                    log = Path(command[command.index("-o") + 1].removesuffix(",txt"))
                    log.write_text("Totals: 2 passed, 0 failed\n")
                return argparse.Namespace(returncode=0, stdout="", stderr="")
            reports = []
            with patch.object(runner, "parse_args", return_value=args), \
                 patch.object(runner, "msvc_environment", return_value=os.environ.copy()), \
                 patch.object(runner, "find_qmake", return_value=root / "qmake"), \
                 patch.object(runner, "find_opencv_pkgconfig", return_value=("opencv4", "4.13")), \
                 patch.object(runner, "test_executable", return_value=binary), \
                 patch.object(runner.shutil, "which", return_value="fake-build-tool"), \
                 patch.object(runner, "run", side_effect=fake_run), \
                 contextlib.redirect_stdout(io.StringIO()):
                for _ in range(2):
                    self.assertEqual(runner.main(), 0)
                    reports.append(json.loads(args.report.read_text()))
            paths = [run["log"] for report in reports for run in report["runs"]]
            self.assertEqual(len(set(paths)), 4)
            self.assertTrue(all("2 passed" in Path(path).read_text() for path in paths))
            self.assertTrue(all(not report["failures"] for report in reports))

    def test_repeat_bounds(self):
        self.assertEqual(runner.positive_repetitions("25"), 25)
        for value in ("0", "-1", "10001"):
            with self.assertRaises(argparse.ArgumentTypeError):
                runner.positive_repetitions(value)

    def test_invalid_deadlines_are_rejected(self):
        for value in ("0", "-1", "nan", "inf", "86401"):
            with self.assertRaises(argparse.ArgumentTypeError):
                runner.positive_seconds(value)


if __name__ == "__main__":
    unittest.main()
