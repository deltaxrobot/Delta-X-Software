#!/usr/bin/env python3
"""Unit tests for the monolith size budget."""

from __future__ import annotations

import importlib.util
import json
from pathlib import Path
import tempfile
import unittest


TOOL = Path(__file__).resolve().parents[2] / "tools" / "check-monoliths.py"
SPEC = importlib.util.spec_from_file_location("check_monoliths", TOOL)
check_monoliths = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(check_monoliths)


class MonolithBudgetTests(unittest.TestCase):
    def setUp(self) -> None:
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        (self.root / "src").mkdir()
        (self.root / "config").mkdir()
        self.write("src/Big.cpp", "void Big::run()\n{\n}\n")
        self.write("src/BigTools.cpp", "void Big::tool()\n{\n}\n")
        self.write("src/Small.cpp", "void Small::run()\n{\n    Big::instance();\n}\n")
        self.budget(6)

    def write(self, relative: str, text: str) -> None:
        with open(self.root / relative, "w", encoding="utf-8", newline="\n") as stream:
            stream.write(text)

    def budget(self, max_lines: int, files: str = "src/Big*.cpp") -> None:
        self.write(
            check_monoliths.BUDGET_PATH,
            json.dumps(
                {
                    "schemaVersion": 1,
                    "monoliths": [
                        {
                            "name": "Big sources",
                            "class": "Big",
                            "files": [files],
                            "maxLines": max_lines,
                        }
                    ],
                }
            ),
        )

    def recorded(self) -> int:
        text = (self.root / check_monoliths.BUDGET_PATH).read_text(encoding="utf-8")
        return json.loads(text)["monoliths"][0]["maxLines"]

    def test_counts_a_last_line_without_a_newline(self) -> None:
        self.write("src/Big.cpp", "one\ntwo")
        self.assertEqual(check_monoliths.count_lines(self.root / "src/Big.cpp"), 2)
        self.write("src/Big.cpp", "")
        self.assertEqual(check_monoliths.count_lines(self.root / "src/Big.cpp"), 0)

    def test_size_at_the_budget_passes(self) -> None:
        self.assertEqual(check_monoliths.check(self.root), [])

    def test_growth_fails_and_points_to_extraction(self) -> None:
        self.write("src/BigTools.cpp", "void Big::tool()\n{\n    more();\n}\n")
        errors = check_monoliths.check(self.root)
        self.assertEqual(len(errors), 1)
        self.assertIn("Big sources grew to 7 lines (budget 6)", errors[0])
        self.assertIn("its own class", errors[0])

    def test_shrinking_fails_until_the_budget_is_lowered(self) -> None:
        self.write("src/BigTools.cpp", "void Big::tool() {}\n")
        errors = check_monoliths.check(self.root)
        self.assertEqual(len(errors), 1)
        self.assertIn("shrank to 4 lines (budget 6)", errors[0])
        self.assertIn("--lower", errors[0])

        self.assertEqual(check_monoliths.lower(self.root), ["Big sources: 6 -> 4"])
        self.assertEqual(self.recorded(), 4)
        self.assertEqual(check_monoliths.check(self.root), [])

    def test_lower_never_raises_a_budget(self) -> None:
        self.write("src/Big.cpp", "void Big::run()\n{\n    one();\n    two();\n}\n")
        self.assertEqual(check_monoliths.lower(self.root), [])
        self.assertEqual(self.recorded(), 6)
        self.assertEqual(len(check_monoliths.check(self.root)), 1)

    def test_methods_moved_to_an_uncounted_file_are_reported(self) -> None:
        self.write("src/BigTools.cpp", "void Big::tool() {}\n")
        self.write("src/Helpers.cpp", "void Big::moved()\n{\n}\n")
        self.budget(4)
        errors = check_monoliths.check(self.root)
        self.assertEqual(len(errors), 1)
        self.assertIn("src/Helpers.cpp defines Big member functions", errors[0])

    def test_a_pattern_without_files_is_reported(self) -> None:
        self.budget(6, files="src/Gone*.cpp")
        errors = check_monoliths.check(self.root)
        self.assertIn("matches no file", errors[0])

    def test_a_broken_budget_file_is_reported(self) -> None:
        self.write(check_monoliths.BUDGET_PATH, "{")
        self.assertIn("invalid config/monolith-budget.json", check_monoliths.check(self.root)[0])
        self.write(check_monoliths.BUDGET_PATH, json.dumps({"schemaVersion": 1, "monoliths": []}))
        self.assertIn("lists no monolith", check_monoliths.check(self.root)[0])

    def test_the_repository_respects_its_budget(self) -> None:
        self.assertEqual(check_monoliths.check(TOOL.parents[1]), [])


if __name__ == "__main__":
    unittest.main()
