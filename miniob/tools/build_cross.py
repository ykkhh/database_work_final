"""Build the Linux observer/tests with an externally installed Windows Zig toolchain.

Usage: python miniob/tools/build_cross.py observer --workspace D:/path/to/workspace
       python miniob/tools/build_cross.py tests --workspace D:/path/to/workspace

The workspace supplies .zig-cross, .cross-build/usr (libevent headers/libraries),
and .kernel-check/sql/parser (generated Flex/Bison sources). These dependencies
are intentionally outside the repository. For a native Linux build, use build-local.sh.
"""
import argparse
import hashlib
import json
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
TARGET = "x86_64-linux-gnu.2.38"
DEFINES = ["-DDEBUG", "-DCONCURRENCY", "-DLINUX", "-DUNIX"]


def invoke(zig, arguments):
    result = subprocess.run([str(zig), *map(str, arguments)], capture_output=True)
    if result.returncode:
        raise RuntimeError((result.stdout + result.stderr).decode(errors="replace"))


def response_file(path, inputs):
    path.write_text("\n".join('"' + str(item).replace("\\", "/") + '"' for item in inputs), encoding="utf-8")
    return "@" + str(path)


def build_observer(base, zig, jobs, force):
    work, generated = base / ".cross-build", base / ".kernel-check"
    objects = work / "objs"
    objects.mkdir(parents=True, exist_ok=True)
    includes = [ROOT / "src", ROOT / "src/observer", ROOT / "src/common", ROOT / "deps",
                ROOT / "deps/3rd/jsoncpp/include", ROOT / "deps/3rd/replxx/include", work / "usr/include", generated]
    flags = ["-target", TARGET, "-std=c++20", "-g0", "-O0", *DEFINES, "-DREPLXX_STATIC"]
    flags += ["-I" + str(path) for path in includes]

    # CONCURRENCY changes the layout of locks, frames and their owners. Reusing
    # objects built with other defines is an ABI error, even if sources are unchanged.
    configuration = {"compiler": str(zig), "compiler_mtime": zig.stat().st_mtime_ns, "flags": flags}
    signature = hashlib.sha256(json.dumps(configuration, sort_keys=True).encode()).hexdigest()
    manifest_path = work / "observer-build.json"
    try:
        previous = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (FileNotFoundError, json.JSONDecodeError):
        previous = {}
    rebuild_all = force or previous.get("status") != "complete" or previous.get("signature") != signature
    manifest = {"status": "building", "signature": signature, **configuration}
    manifest_path.write_text(json.dumps(manifest, indent=2), encoding="utf-8")

    sources = sorted(
        list((ROOT / "src/common").rglob("*.cpp")) + list((ROOT / "src/observer").rglob("*.cpp")) +
        list((ROOT / "src/observer").rglob("*.c")) +
        [path for path in (ROOT / "src/oblsm").rglob("*.cpp")
         if not {"client", "benchmarks"} & set(path.relative_to(ROOT / "src/oblsm").parts)] +
        list((ROOT / "deps/3rd/jsoncpp/src/lib_json").glob("*.cpp")) +
        [path for path in (ROOT / "deps/3rd/replxx/src").iterdir() if path.suffix in (".cpp", ".cxx")] +
        list((generated / "sql/parser").glob("*.cpp")))
    sources = [path for path in sources if path.name != "join_physical_operator.cpp"]
    newest_header = max(path.stat().st_mtime_ns for folder in (ROOT / "src", generated)
                        for path in folder.rglob("*.h"))
    print(f"Observer: {len(sources)} translation units, CONCURRENCY=ON, full rebuild={rebuild_all}", flush=True)

    def compile_item(source):
        object_file = objects / (source.stem + "-" + hashlib.sha256(str(source).encode()).hexdigest()[:10] + ".o")
        if (not rebuild_all and object_file.exists() and
                object_file.stat().st_mtime_ns >= max(source.stat().st_mtime_ns, newest_header)):
            return object_file
        options = [option for option in flags if not (source.suffix == ".c" and option == "-std=c++20")]
        try:
            invoke(zig, ["cc" if source.suffix == ".c" else "c++", *options, "-c", source, "-o", object_file])
        except RuntimeError as error:
            raise RuntimeError(f"{source}\n{error}") from error
        return object_file

    compiled, errors = [], []
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        pending = [pool.submit(compile_item, source) for source in sources]
        for index, future in enumerate(as_completed(pending), 1):
            try:
                compiled.append(future.result())
            except Exception as error:
                errors.append(str(error))
                print(error, flush=True)
            if index % 25 == 0:
                print(f"{index}/{len(sources)} compiled or checked", flush=True)
    if errors:
        raise SystemExit(f"Failed to compile {len(errors)} translation units")
    libraries = work / "usr/lib/x86_64-linux-gnu"
    inputs = sorted(compiled) + [libraries / "libevent_pthreads.a", libraries / "libevent_core.a"]
    link = response_file(work / "link.rsp", inputs)
    invoke(zig, ["c++", "-target", TARGET, link, "-lpthread", "-ldl", "-o", work / "observer"])
    manifest.update(status="complete", object_count=len(compiled))
    manifest_path.write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    print("Linked", work / "observer", flush=True)


def build_tests(base, zig, jobs, selected):
    work = base / ".cross-build"
    manifest = json.loads((work / "observer-build.json").read_text(encoding="utf-8"))
    if manifest.get("status") != "complete" or not all(flag in manifest.get("flags", []) for flag in DEFINES):
        raise SystemExit("Build observer with the same DEBUG/CONCURRENCY defines before linking tests")
    tests = sorted(path for folder in ("common", "observer", "oblsm")
                   for path in (ROOT / "unittest" / folder).glob("*.cpp"))
    if selected:
        missing = set(selected) - {path.stem for path in tests}
        if missing:
            raise SystemExit(f"Unknown test programs: {sorted(missing)}")
        tests = [path for path in tests if path.stem in selected]
    target = work / "tests"
    target.mkdir(exist_ok=True)
    gtest = ROOT / "deps/3rd/googletest/googletest"
    includes = [ROOT, ROOT / "src", ROOT / "src/observer", ROOT / "src/common",
                ROOT / "deps/3rd/jsoncpp/include", ROOT / "unittest", gtest, gtest / "include",
                work / "usr/include", base / ".kernel-check"]
    flags = ["-target", TARGET, "-std=c++20", "-g0", "-O0", *DEFINES]
    flags += ["-I" + str(path) for path in includes]
    for name in ("gtest-all", "gtest_main"):
        invoke(zig, ["c++", *flags, "-c", gtest / "src" / (name + ".cc"), "-o", target / (name + ".o")])
    used = [Path(line.strip('"')) for line in (work / "link.rsp").read_text(encoding="utf-8").splitlines()]
    archive = target / "libminitest-concurrent.a"
    # Start with a new archive so removed translation units cannot survive as old members.
    if archive.exists():
        archive.unlink()
    inputs = [path for path in used if path.suffix == ".o" and not path.name.startswith("main-")]
    inputs.append(target / "gtest-all.o")
    invoke(zig, ["ar", "rcs", archive, response_file(target / "archive.rsp", inputs)])
    libevent = [path for path in used if path.suffix == ".a"]
    def compile_test(source):
        extra = [] if "int main(" in source.read_text(encoding="utf-8") else [target / "gtest_main.o"]
        invoke(zig, ["c++", *flags, source, *extra, archive, *libevent, "-lpthread", "-ldl", "-o", target / source.stem])
        return source.stem

    errors = []
    with ThreadPoolExecutor(max_workers=min(jobs, 4)) as pool:
        pending = {pool.submit(compile_test, source): source for source in tests}
        for future in as_completed(pending):
            try:
                print("Linked test", future.result(), flush=True)
            except Exception as error:
                errors.append(pending[future].stem)
                print("Failed", pending[future], str(error), flush=True)
    print(f"Built {len(tests) - len(errors)} of {len(tests)} test executables. Failed: {errors}", flush=True)
    if errors:
        raise SystemExit(1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kind", choices=("observer", "tests"))
    parser.add_argument("--workspace", type=Path, default=ROOT.parents[2])
    parser.add_argument("--jobs", type=int, default=6)
    parser.add_argument("--force", action="store_true", help="Recompile every observer object")
    parser.add_argument("--test", action="append", help="Relink only this test program; may be repeated")
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    base = args.workspace.resolve()
    zig = base / ".zig-cross/zig-x86_64-windows-0.14.1/zig.exe"
    if not zig.is_file():
        parser.error(f"Missing external Zig compiler: {zig}")
    os.environ["ZIG_GLOBAL_CACHE_DIR"] = str(base / ".zig-cache")
    if args.kind == "observer":
        build_observer(base, zig, args.jobs, args.force)
    else:
        build_tests(base, zig, args.jobs, args.test)


if __name__ == "__main__":
    main()
