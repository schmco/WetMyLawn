#!/usr/bin/env python3
"""Format (or check) all project C/C++ sources with clang-format.

Usage (from an ESP-IDF shell, where esp-clang's clang-format is on PATH):
    python tools/format.py           # format files in place
    python tools/format.py --check   # report unformatted files, exit 1 if any

Style comes from the .clang-format file in the repository root.
"""

import argparse
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCE_DIRS = ["main", "components"]
EXTENSIONS = {".c", ".h", ".cpp", ".hpp"}


def find_sources():
    files = []
    for d in SOURCE_DIRS:
        for path in (ROOT / d).rglob("*"):
            if path.suffix in EXTENSIONS and "build" not in path.parts:
                files.append(path)
    return sorted(files)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="only check, do not modify files")
    parser.add_argument("--clang-format", default="clang-format", help="clang-format executable")
    args = parser.parse_args()

    exe = shutil.which(args.clang_format)
    if exe is None:
        sys.exit(f"'{args.clang_format}' not found. Run from an ESP-IDF shell or pass --clang-format.")

    files = find_sources()
    if args.check:
        cmd = [exe, "--style=file", "--dry-run", "--Werror"]
    else:
        cmd = [exe, "--style=file", "-i"]

    result = subprocess.run(cmd + [str(f) for f in files], cwd=ROOT)
    verb = "checked" if args.check else "formatted"
    print(f"{verb} {len(files)} files" + (" - FAILED" if result.returncode else ""))
    return result.returncode


if __name__ == "__main__":
    sys.exit(main())
