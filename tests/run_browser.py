"""Run browser scripts against an isolated demo using the normal Core clock."""

import argparse
import os
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "exp"))
from common.services import ROOT, services


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=ROOT, help="Optional archived baseline checkout")
    parser.add_argument("scripts", nargs="*", help="Browser test filenames")
    args = parser.parse_args()
    root = args.root.resolve()
    scripts = sorted(root.joinpath("tests").glob("browser_*.py"))
    if args.scripts:
        scripts = [script for script in scripts if script.name in args.scripts]
        if len(scripts) != len(set(args.scripts)):
            parser.error("Unknown browser test filename")
    failed = False
    for script in scripts:
        print(f"RUN {script.name}", flush=True)
        with services(sys.stdout, root=root) as client:
            try:
                result = subprocess.run([sys.executable, str(script)], cwd=root,
                                        env={**os.environ, "ER_TEST_URL": client.url}, timeout=240)
                exit_code = result.returncode
            except subprocess.TimeoutExpired:
                exit_code = 124
        print(f"{'PASS' if exit_code == 0 else 'FAIL'} {script.name} exit={exit_code}", flush=True)
        failed |= exit_code != 0
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
