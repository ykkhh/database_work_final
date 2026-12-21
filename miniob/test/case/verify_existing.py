"""Check every existing SQL case with a golden result against a supplied observer."""
import argparse
from contextlib import nullcontext
from difflib import unified_diff
from pathlib import Path
from tempfile import TemporaryDirectory

from miniob_test import EvalResult, TestSuite


def verify(binary, work_dir=None, test_names=None):
    base = Path(__file__).resolve().parent
    names = sorted(p.stem for p in (base / "result").glob("*.result") if (base / "test" / (p.stem + ".test")).is_file())
    if not names:
        raise RuntimeError("No paired SQL fixtures and expected results")
    if test_names:
        requested = test_names.split(",")
        missing = set(requested) - set(names)
        if missing:
            raise ValueError("Unknown paired SQL fixtures: " + ", ".join(sorted(missing)))
        names = requested
    context = TemporaryDirectory(prefix="miniob-regression-") if work_dir is None else nullcontext(work_dir)
    with context as directory:
        work = Path(directory)
        (work / "bin").mkdir(parents=True, exist_ok=True)
        observer = work / "bin/observer"
        if observer.is_symlink():
            observer.unlink()
        observer.symlink_to(binary.resolve(strict=True))
        suite = TestSuite()
        suite.set_test_case_base_dir(str(base / "test"))
        suite.set_test_result_base_dir(str(base / "result"))
        suite.set_test_result_tmp_dir(str(work / "actual"))
        suite.set_db_server_base_dir(str(work))
        suite.set_db_data_dir(str(work / "database"))
        suite.set_db_config(str(base.parents[1] / "etc/observer.ini"))
        suite.set_use_unix_socket(True)
        suite.set_test_names(names)
        evaluation = EvalResult()
        ran = suite.run(evaluation)
        outcomes = evaluation.get_message().splitlines()
        print("\n".join(outcomes))
        if not ran or sorted(outcomes) != sorted(name + " is success" for name in names):
            for name in names:
                if name + " is success" in outcomes:
                    continue
                actual = work / "actual" / (name + ".result.tmp")
                expected = base / "result" / (name + ".result")
                if actual.is_file():
                    diff = list(unified_diff(expected.read_text().upper().splitlines(),
                                             actual.read_text().upper().splitlines(),
                                             fromfile=str(expected), tofile=str(actual), lineterm=""))
                    print("\n".join(diff[:160]))
                    if len(diff) > 160:
                        print("... diff truncated; use --work-dir to retain complete actual results")
            if work_dir is not None:
                print("Retained test output: " + str(work.resolve()))
            raise SystemExit("Some original cases failed or did not run")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("observer", type=Path)
    parser.add_argument("--work-dir", type=Path, help="Retain actual results and observer logs in this directory")
    parser.add_argument("--test-cases", help="Comma-separated fixture names (default: all paired fixtures)")
    args = parser.parse_args()
    verify(args.observer, args.work_dir, args.test_cases)
