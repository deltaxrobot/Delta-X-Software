#!/usr/bin/env python3
"""Keep the legacy monolith classes from growing.

`RobotWindow` and `GcodeScript` are taken apart one piece at a time.
`config/monolith-budget.json` records how many lines each of them has. This
check fails when one of them has more lines than its budget. It also fails
when one has fewer lines and the budget was not lowered, so the lines that
were moved out cannot come back later.

    python tools/check-monoliths.py           # check
    python tools/check-monoliths.py --lower   # record a smaller size
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
from typing import NamedTuple


BUDGET_PATH = "config/monolith-budget.json"
SOURCE_ROOT = "src"


class Monolith(NamedTuple):
    name: str
    patterns: list[str]
    max_lines: int
    class_name: str


def count_lines(path: Path) -> int:
    data = path.read_bytes()
    lines = data.count(b"\n")
    if data and not data.endswith(b"\n"):
        lines += 1
    return lines


def load_budget(path: Path) -> list[Monolith]:
    document = json.loads(path.read_text(encoding="utf-8"))
    if document.get("schemaVersion") != 1:
        raise ValueError("schemaVersion must be 1")
    monoliths: list[Monolith] = []
    for entry in document.get("monoliths", []):
        name = entry.get("name")
        patterns = entry.get("files")
        max_lines = entry.get("maxLines")
        if not isinstance(name, str) or not name:
            raise ValueError("every monolith needs a name")
        if not isinstance(patterns, list) or not patterns:
            raise ValueError(f"{name}: files must be a list of paths or patterns")
        if not isinstance(max_lines, int) or isinstance(max_lines, bool) or max_lines < 0:
            raise ValueError(f"{name}: maxLines must be a whole number")
        monoliths.append(Monolith(name, patterns, max_lines, entry.get("class", "")))
    if not monoliths:
        raise ValueError("the budget lists no monolith")
    return monoliths


def files_of(root: Path, monolith: Monolith) -> list[Path]:
    found: set[Path] = set()
    for pattern in monolith.patterns:
        found.update(path for path in root.glob(pattern) if path.is_file())
    return sorted(found)


def measure(root: Path, monolith: Monolith) -> int:
    return sum(count_lines(path) for path in files_of(root, monolith))


def member_definitions_outside(root: Path, monolith: Monolith) -> list[str]:
    """Find member functions of the class that live outside its listed files.

    Without this, a monolith could shrink on paper by moving its methods to a
    file with another name.
    """
    if not monolith.class_name:
        return []
    definition = re.compile(
        rb"^[A-Za-z_][^\n]*\b" + re.escape(monolith.class_name).encode() + rb"::~?\w+\s*\(",
        re.MULTILINE,
    )
    listed = set(files_of(root, monolith))
    outside: list[str] = []
    for path in sorted((root / SOURCE_ROOT).rglob("*.cpp")):
        if path in listed:
            continue
        if definition.search(path.read_bytes()):
            outside.append(path.relative_to(root).as_posix())
    return outside


def check(root: Path, budget_path: Path | None = None) -> list[str]:
    budget_path = budget_path or root / BUDGET_PATH
    try:
        monoliths = load_budget(budget_path)
    except (OSError, UnicodeDecodeError, json.JSONDecodeError, ValueError) as exc:
        return [f"invalid {BUDGET_PATH}: {exc}"]

    errors: list[str] = []
    for monolith in monoliths:
        files = files_of(root, monolith)
        if not files:
            errors.append(
                f"{monolith.name}: {', '.join(monolith.patterns)} matches no file; "
                f"remove the entry from {BUDGET_PATH} if the code is gone"
            )
            continue
        lines = sum(count_lines(path) for path in files)
        if lines > monolith.max_lines:
            errors.append(
                f"{monolith.name} grew to {lines} lines (budget {monolith.max_lines}). "
                "Put the new code in its own class with a test and let the monolith "
                "only create and connect it. Do not squeeze lines to fit, and do not "
                "raise the budget."
            )
        elif lines < monolith.max_lines:
            errors.append(
                f"{monolith.name} shrank to {lines} lines (budget {monolith.max_lines}). "
                "Run `python tools/check-monoliths.py --lower` and commit the new budget."
            )
        for relative in member_definitions_outside(root, monolith):
            errors.append(
                f"{relative} defines {monolith.class_name} member functions but is not "
                f"counted under {monolith.name}; move the code to its own class or name "
                f"the file so that it matches {', '.join(monolith.patterns)}"
            )
    return errors


def lower(root: Path, budget_path: Path | None = None) -> list[str]:
    """Write smaller sizes to the budget. A budget is never raised."""
    budget_path = budget_path or root / BUDGET_PATH
    document = json.loads(budget_path.read_text(encoding="utf-8"))
    monoliths = load_budget(budget_path)
    changes: list[str] = []
    for entry, monolith in zip(document["monoliths"], monoliths):
        if not files_of(root, monolith):
            continue
        lines = measure(root, monolith)
        if lines < monolith.max_lines:
            entry["maxLines"] = lines
            changes.append(f"{monolith.name}: {monolith.max_lines} -> {lines}")
    if changes:
        with open(budget_path, "w", encoding="utf-8", newline="\n") as stream:
            stream.write(json.dumps(document, indent=2) + "\n")
    return changes


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--lower",
        action="store_true",
        help="record the current size of every monolith that shrank",
    )
    arguments = parser.parse_args()
    root = Path(__file__).resolve().parents[1]

    if arguments.lower:
        try:
            for change in lower(root):
                print(f"Lowered {change}")
        except (OSError, UnicodeDecodeError, json.JSONDecodeError, ValueError) as exc:
            print(f"invalid {BUDGET_PATH}: {exc}")
            return 1

    errors = check(root)
    if errors:
        print("Monolith budget failed:")
        for error in errors:
            print(f"- {error}")
        return 1
    print("Monolith budget is respected")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
