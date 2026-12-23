"""Audit static Windows imports in the portable desktop package."""

import json
from pathlib import Path
import sys

import pefile


def check(package, catalog):
    files = {
        path.name.lower(): path
        for path in package.rglob("*")
        if path.suffix.lower() in (".dll", ".exe") and "script-example" not in path.parts
    }
    # VC ships optional DLLs for other languages. Check only the ones reached
    # by the executables, Qt plugins or their transitive dependencies.
    pending = [
        name for name in files
        if not name.startswith(("msvcp", "concrt", "vcruntime", "vccorlib"))
    ]
    seen = set()
    exports = {}
    failures = []
    checked = 0
    while pending:
        name = pending.pop()
        if name in seen:
            continue
        seen.add(name)
        with pefile.PE(str(files[name]), fast_load=True) as pe:
            header = pe.OPTIONAL_HEADER
            if pe.FILE_HEADER.Machine != 0x8664 or (
                header.MajorSubsystemVersion, header.MinorSubsystemVersion
            ) > (6, 1):
                failures.append(f"{name} requires a different platform")
            pe.parse_data_directories([1])
            for entry in pe.DIRECTORY_ENTRY_IMPORT:
                dll = entry.dll.decode().lower()
                # Universal CRT is a documented prerequisite on Windows 7.
                if dll.startswith("api-ms-win-crt-"):
                    continue
                if dll in files:
                    pending.append(dll)
                    if dll not in exports:
                        with pefile.PE(str(files[dll]), fast_load=True, max_symbol_exports=65536) as lib:
                            lib.parse_data_directories([0])
                            symbols = lib.DIRECTORY_ENTRY_EXPORT.symbols
                            exports[dll] = {s.name for s in symbols} | {s.ordinal for s in symbols}
                elif dll not in exports:
                    source = catalog / (dll + ".json")
                    if not source.is_file():
                        failures.append(f"{name} requires uncatalogued {dll}")
                        continue
                    symbols = json.loads(source.read_text(encoding="utf-8"))["exports"]
                    exports[dll] = {
                        s["name"].encode() for s in symbols if s.get("name")
                    } | {s["ordinal"] for s in symbols}
                for symbol in entry.imports:
                    checked += 1
                    value = symbol.name or symbol.ordinal
                    if value not in exports[dll]:
                        failures.append(f"{name} requires missing {dll} {value}")
    print(f"Checked {len(seen)} PE files and {checked} imports")
    for error in failures:
        print(error)
    return bool(failures)


if __name__ == "__main__":
    sys.exit(check(Path(sys.argv[1]), Path(sys.argv[2])))
