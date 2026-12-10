#!/usr/bin/env python3
"""Unit tests for the QtTest result checks in the test runner."""

from __future__ import annotations

import importlib.util
from pathlib import Path
import sys
import unittest


RUNNER = Path(__file__).resolve().parents[2] / "tools/run-tests.py"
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


if __name__ == "__main__":
    unittest.main()
