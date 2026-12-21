"""Run each original CTest executable in a fresh working directory on Linux."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


def run(directory):
    suite = Path(__file__).resolve().parents[2] / "unittest"
    names = sorted(p.stem for category in ("common", "observer", "oblsm")
                   for p in (suite / category).glob("*.cpp"))
    failed = []
    with tempfile.TemporaryDirectory(prefix="miniob-ctest-") as tmp:
        for name in names:
            source = directory / name
            if not source.is_file():
                print(f"MISSING {name}", flush=True)
                failed.append(name)
                continue
            with tempfile.TemporaryDirectory(dir=tmp) as cwd:
                executable = Path(cwd) / name
                shutil.copyfile(source, executable)
                executable.chmod(0o755)
                try:
                    result = subprocess.run([str(executable)], cwd=cwd, capture_output=True,
                                            timeout=600, env={**os.environ, "TMPDIR": cwd})
                    if result.returncode == 0:
                        print(f"PASS {name}", flush=True)
                        continue
                    print((result.stdout + result.stderr).decode(errors="replace"), flush=True)
                except subprocess.TimeoutExpired:
                    print("Timed out after 600 seconds", flush=True)
                print(f"FAIL {name}", flush=True)
                failed.append(name)
    print(f"Passed {len(names) - len(failed)} / {len(names)} kernel test programs", flush=True)
    if failed:
        raise SystemExit("Failed: " + ", ".join(failed))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("directory", type=Path)
    run(parser.parse_args().directory.resolve())
