#!/usr/bin/env python3
"""Run clang-tidy static analysis on all project C/C++ sources.

Usage (from an ESP-IDF shell, where esp-clang's clang-tidy is on PATH):
    python tools/static_check.py                # analyse, exit 1 if there are findings
    python tools/static_check.py --reconfigure  # force a fresh configure of build_clang first
    python tools/static_check.py main/main.cpp  # analyse only the given files

Why a separate build folder: clang-tidy needs a compilation database made by the clang toolchain.
The normal build/ uses GCC, whose flags and sysroot clang does not understand. So this script configures
build_clang/ with IDF_TOOLCHAIN=clang and a private copy of sdkconfig (otherwise the shared root sdkconfig
would be switched to clang and the next GCC build would rebuild everything).
Nothing is compiled in build_clang/, it is only configured.

Rules come from the .clang-tidy file in the repository root.
"""

import argparse
import os
import re
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD_DIR = ROOT / "build_clang"
SOURCE_DIRS = ["main", "components"]
EXTENSIONS = {".c", ".cpp"}  # headers are analysed through the sources that include them


def find_sources():
    files = []
    for d in SOURCE_DIRS:
        for path in (ROOT / d).rglob("*"):
            if path.suffix in EXTENSIONS and "build" not in path.parts:
                files.append(path)
    return sorted(files)


def configure():
    idf_path = os.environ.get("IDF_PATH")
    if not idf_path:
        sys.exit("IDF_PATH is not set. Run from an ESP-IDF shell.")
    BUILD_DIR.mkdir(exist_ok=True)
    # Private sdkconfig copy: keeps project options in sync, but the toolchain switch stays in build_clang/.
    shutil.copyfile(ROOT / "sdkconfig", BUILD_DIR / "sdkconfig")
    env = dict(os.environ, IDF_TOOLCHAIN="clang")
    cmd = [sys.executable, str(Path(idf_path) / "tools" / "idf.py"),
           "-B", str(BUILD_DIR), "-D", f"SDKCONFIG={BUILD_DIR / 'sdkconfig'}", "reconfigure"]
    print("Configuring build_clang/ (clang toolchain) ...")
    log = BUILD_DIR / "configure.log"
    with open(log, "w") as fw:
        result = subprocess.run(cmd, cwd=ROOT, env=env, stdout=fw, stderr=subprocess.STDOUT)
    if result.returncode != 0:
        sys.exit(f"Configure failed, see {log}")


DIAG_RE = re.compile(r"^(?P<file>.+?):(?P<line>\d+):(?P<col>\d+): (?P<sev>warning|error): ")


def run_tidy(exe, header_filter, path):
    cmd = [exe, "-p", str(BUILD_DIR), f"--header-filter={header_filter}", "--quiet", str(path)]
    result = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, errors="replace")
    return path, result.stdout


def split_findings(output):
    """Split clang-tidy output into (location, text) blocks, one per warning/error incl. its notes.
    Keeps only findings located in this project (clang-analyzer paths can end in ESP-IDF headers)."""
    blocks, current = [], None
    for line in output.splitlines():
        m = DIAG_RE.match(line)
        if m:
            current = [m, [line]]
            blocks.append(current)
        elif current is not None:
            current[1].append(line)
    result = []
    for m, lines in blocks:
        file = Path(m["file"]).resolve()
        if ROOT not in file.parents:
            continue
        location = (file, int(m["line"]), int(m["col"]), lines[0].split(": ", 2)[-1])
        result.append((location, "\n".join(lines)))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("files", nargs="*", help="files to analyse (default: all sources)")
    parser.add_argument("--reconfigure", action="store_true", help="configure build_clang/ even if it exists")
    parser.add_argument("--clang-tidy", default="clang-tidy", help="clang-tidy executable")
    args = parser.parse_args()

    exe = shutil.which(args.clang_tidy)
    if exe is None:
        sys.exit(f"'{args.clang_tidy}' not found. Run from an ESP-IDF shell or pass --clang-tidy.")

    db = BUILD_DIR / "compile_commands.json"
    sdkconfig_newer = db.exists() and (ROOT / "sdkconfig").stat().st_mtime > db.stat().st_mtime
    if args.reconfigure or not db.exists() or sdkconfig_newer:
        configure()

    files = [Path(f).resolve() for f in args.files] if args.files else find_sources()
    # Only report findings in this project's headers, not in ESP-IDF headers.
    root_re = re.escape(str(ROOT)).replace(r"\\", r"[\\/]").replace("/", r"[\\/]")
    header_filter = root_re + r"[\\/](main|components)[\\/].*"

    seen = set()  # a finding in a header is reported once, not once per including source
    with ThreadPoolExecutor() as pool:
        for path, out in pool.map(lambda f: run_tidy(exe, header_filter, f), files):
            new = [(loc, text) for loc, text in split_findings(out) if loc not in seen]
            seen.update(loc for loc, _ in new)
            print(f"== {path.relative_to(ROOT)}: {len(new)} finding(s)")
            for _, text in new:
                print(text)

    print(f"\nanalysed {len(files)} files, {len(seen)} finding(s)")
    return 1 if seen else 0


if __name__ == "__main__":
    sys.exit(main())
