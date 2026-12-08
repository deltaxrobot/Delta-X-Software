"""Stage the native uv executable for a desktop package, verifying its wheel hash."""
import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("output", type=Path)
    parser.add_argument("--platform", help="pip wheel platform tag for a cross-build")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as temp:
        cmd = [sys.executable, "-m", "pip", "download", "--no-deps", "--only-binary=:all:",
               "--require-hashes", "-r", str(Path(__file__).with_name("uv-build-requirements.txt")),
               "--dest", temp]
        if args.platform:
            cmd.extend(["--platform", args.platform])
        subprocess.run(cmd, check=True)
        wheel, = Path(temp).glob("uv-*.whl")
        name = "uv.exe" if "win_amd64" in wheel.name else "uv"
        with zipfile.ZipFile(wheel) as archive:
            member, = [p for p in archive.namelist() if p.endswith(".data/scripts/" + name)]
            args.output.mkdir(parents=True, exist_ok=True)
            with archive.open(member) as src, (args.output / name).open("wb") as dest:
                shutil.copyfileobj(src, dest)
            (args.output / name).chmod(0o755)


if __name__ == "__main__":
    main()
