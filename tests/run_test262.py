# XJS Engine
# tests/run_test262.py    2026-12-28
#  ______     __  __     ______     ______     __     __
# /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
# \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
#  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
#   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
#
# @link    : https://github.com/shezw/xjs
# @author  : shezw
# @email   : hello@shezw.com

"""Run official Test262 files in isolated XJS processes. See docs/test262.md."""

import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from functools import lru_cache, partial
from itertools import islice
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

try:
    import yaml
except ImportError:
    print("Test262 requires PyYAML. Install it with python3 -m pip install PyYAML.", file=sys.stderr)
    raise SystemExit(2)

LOADER = getattr(yaml, "CSafeLoader", yaml.SafeLoader)
FRONTMATTER = re.compile(br"/\*---(.*?)---\*/", re.S)
STRICT = b'"use strict";\n'
FLAGS = {"async", "raw", "onlyStrict", "noStrict", "module", "generated",
         "CanBlockIsFalse", "CanBlockIsTrue", "non-deterministic"}
HOST_API = re.compile(br"\$262\.([a-zA-Z_0-9]+)")
RESOURCE = re.compile(r"too many |cannot allocate |overflow|limit exceeded|out of memory|chain too deep", re.I)
SMOKE = Path(__file__).with_name("test262-smoke.txt")


@dataclass(frozen=True)
class Case:
    path: str
    mode: str
    includes: tuple
    async_test: bool
    phase: str
    error: str
    skip: str = ""


@dataclass(frozen=True)
class Result:
    status: str
    phase: str = ""
    detail: str = ""


def modes(flags):
    # A raw module (e.g. hashbang/module.js) keeps its original source
    # and does not load harness scripts, but still needs the module goal.
    if len(flags & {"module", "onlyStrict", "noStrict"}) > 1 or (
            "raw" in flags and flags & {"onlyStrict", "noStrict"}):
        raise ValueError(f"conflicting flags: {sorted(flags)}")
    if "module" in flags:
        return ("module",)
    if "raw" in flags:
        return ("raw",)
    if "onlyStrict" in flags:
        return ("strict",)
    if "noStrict" in flags:
        return ("sloppy",)
    return ("sloppy", "strict")


def includes(meta, flags):
    if "raw" in flags:
        return ()
    names = ["assert.js", "sta.js"]
    if "async" in flags:
        names.append("doneprintHandle.js")
    names.extend(meta.get("includes", []))
    for name in names:
        if Path(name).is_absolute() or ".." in Path(name).parts:
            raise ValueError(f"invalid harness path: {name}")
    return tuple(names)


def skip_reason(path, flags, helpers, source, phase, engine):
    if path.startswith(("intl402/", "staging/intl402/")):
        return "ECMA-402"
    if flags - FLAGS:
        return "unsupported flag: " + ",".join(sorted(flags - FLAGS))
    if "CanBlockIsTrue" in flags or ("CanBlockIsFalse" in flags and engine != "host"):
        return "CanBlock"
    if phase in ("parse", "resolution"):
        return ""
    if engine != "host" and phase == "runtime":
        return "CLI lacks exception constructor identity"
    # Only exclude host operations. Missing JS features are test failures.
    if engine != "host" and "detachArrayBuffer.js" in helpers:
        return "$262.detachArrayBuffer"
    if "atomicsHelper.js" in helpers:
        return "$262.agent"
    apis = {s.decode() for s in HOST_API.findall(source)}
    if engine == "host":
        apis -= {"gc", "global", "evalScript", "detachArrayBuffer"}
    if apis:
        return "$262." + sorted(apis)[0]
    return ""


def cases(options, files):
    for rel in files:
        source = (options.suite / "test" / rel).read_bytes()
        match = FRONTMATTER.search(source)
        if not match:
            raise ValueError(f"{rel}: missing Test262 metadata")
        try:
            meta = yaml.load(match[1], Loader=LOADER)
            if options.feature and not set(options.feature).intersection(meta.get("features", [])):
                continue
            flags = set(meta.get("flags", []))
            helpers = includes(meta, flags)
            negative = meta.get("negative", {})
            phase, error = negative.get("phase", ""), negative.get("type", "")
            if "negative" in meta and (phase not in ("parse", "resolution", "runtime") or not error
                                       or (phase == "resolution" and "module" not in flags)):
                raise ValueError(f"invalid negative test: {negative}")
            reason = skip_reason(rel, flags, helpers, source, phase, options.engine)
            for mode in modes(flags):
                if not options.mode or mode == options.mode:
                    yield Case(rel, mode, helpers, "async" in flags, phase, error, reason)
        except (yaml.YAMLError, KeyError, TypeError, AttributeError, ValueError) as exc:
            raise ValueError(f"{rel}: {exc}") from exc


def selected(options):
    root = options.suite / "test"
    picks = options.paths
    if not (picks or options.all or options.feature):
        picks = [s.strip() for s in SMOKE.read_text().splitlines()
                 if s.strip() and not s.lstrip().startswith("#")]
    found = set()
    for name in picks or ["."]:
        name = name.removeprefix("test/")
        path = root / name
        if Path(name).is_absolute() or ".." in Path(name).parts or not path.exists():
            raise ValueError(f"unknown test path: {name}")
        paths = path.rglob("*.js") if path.is_dir() else (path,)
        for p in paths:
            if p.suffix == ".js" and "_FIXTURE" not in p.name:
                found.add(p.relative_to(root).as_posix())
    ordered = sorted(found)
    if options.shard:
        n, count = options.shard
        ordered = ordered[n-1::count]
    return ordered


def verdict(case, status, stdout, stderr):
    """Decode the test host protocol. No generic nonzero exit satisfies a negative."""
    detail = stderr.strip()
    if status < 0:
        return Result("crash", detail=f"signal {-status} {detail}".strip())
    if status == 7:
        return Result("harness", "harness", detail)
    if status == 3:
        return Result("oom", detail=detail)
    if status == 13:
        return Result("fail", "runtime", detail or "pending module")
    if status not in (0, 1, 2, 6):
        return Result("error", detail=detail or f"exit {status}")
    if status in (1, 6) and RESOURCE.search(detail.split(" near ", 1)[0]):
        return Result("limit", "parse" if status == 1 else "resolution", detail)
    if status in (1, 6) and detail.startswith(("cannot open module", "cannot read module")):
        return Result("fail", "resolution", detail)
    phase = {0: "", 1: "parse", 2: "runtime", 6: "resolution"}[status]
    if case.phase:
        thrown = re.match(r"Uncaught ([\w$]+)(?=:|\s|$)", detail)
        actual = ("SyntaxError" if status in (1, 6) else
                  thrown[1] if status == 2 and thrown else "")
        if (phase, actual) == (case.phase, case.error):
            return Result("pass")
        detail = f"expected {case.phase} {case.error}, got {phase or 'success'} {detail}"
        return Result("fail", phase or case.phase, detail.strip())
    if status:
        return Result("fail", phase, detail or f"exit {status}")
    if case.async_test:
        messages = [s for s in stdout.splitlines() if s.startswith("Test262:AsyncTest")]
        if messages != ["Test262:AsyncTestComplete"]:
            return Result("fail", "async", " / ".join(messages) or "missing $DONE")
    return Result("pass")


def invoke(cmd, timeout):
    proc = subprocess.run(cmd, stdin=subprocess.DEVNULL, capture_output=True, timeout=timeout)
    return (proc.returncode, proc.stdout.decode("utf-8", "replace"),
            proc.stderr.decode("utf-8", "replace"))


def host_command(case, options):
    cmd = [options.build / "test262-host"]
    if options.no_jit:
        cmd.append("--no-jit")
    if case.mode in ("strict", "module"):
        cmd.append("--" + case.mode)
    if case.phase in ("parse", "resolution"):
        cmd.append("--check")
    cmd.append(options.suite / "test" / case.path)
    cmd.extend(options.suite / "harness" / filename for filename in case.includes)
    return cmd


@lru_cache(maxsize=128)
def harness_bytes(path):
    return path.read_bytes() + b"\n"


def standalone(case, options):
    # Supplemental CLI/bytecode measurements use one translation unit.
    # The C host is the reference path for separate global scripts.
    src = options.suite / "test" / case.path
    check_only = case.phase in ("parse", "resolution")
    text = src.read_bytes()
    with tempfile.TemporaryDirectory(dir=options.build) as tmp:
        folder = Path(tmp)
        entry = folder / src.name
        if case.mode == "module" or b"import" in text:
            for fixture in src.parent.glob("*_FIXTURE*"):
                if fixture.is_file():
                    shutil.copyfile(fixture, folder / fixture.name)
        if case.mode == "module":
            entry = entry.with_suffix(".mjs")
            # A self-import resolves to this same canonical module.
            (folder / src.name).symlink_to(entry.name)
        with entry.open("wb") as out:
            if case.mode == "strict":
                out.write(STRICT)
            if not check_only:
                for name in case.includes:
                    out.write(harness_bytes(options.suite / "harness" / name))
            out.write(text)

        cmd = [options.build / "xjs"]
        if options.no_jit:
            cmd.append("--no-jit")
        if check_only or options.engine == "rt":
            bytecode = folder / "result.xjb"
            status, stdout, stderr = invoke(cmd + ["compile", entry, bytecode], options.timeout)
            if status == 0 and not bytecode.is_file():
                return Result("error", detail="compiler did not write bytecode")
            if status == 0 and not check_only:
                status, stdout, stderr = invoke([options.build / "xjs-rt", bytecode], options.timeout)
                if status == 1:
                    return Result("error", detail=stdout or stderr or "bytecode reader failed")
        else:
            status, stdout, stderr = invoke(cmd + ["run", entry], options.timeout)
        if status == 1:
            match = re.match(r"(Compile|Module) error: (.*)", stdout, re.S)
            if not match:
                return Result("error", detail=stdout or stderr or "unknown CLI failure")
            stderr = match[2]
            if match[1] == "Module" and stderr.startswith("resolution: "):
                status = 6
                stderr = stderr.removeprefix("resolution: ")
        return verdict(case, status, stdout, stderr or (stdout if status else ""))


def run(case, options):
    if case.skip:
        return Result("skip", detail=case.skip)
    try:
        if options.engine == "host":
            return verdict(case, *invoke(host_command(case, options), options.timeout))
        return standalone(case, options)
    except subprocess.TimeoutExpired:
        return Result("timeout", detail=f"exceeded {options.timeout:g}s")
    except OSError as exc:
        return Result("error", detail=str(exc))


def parse_shard(value):
    n, count = map(int, value.split("/"))
    if not 1 <= n <= count:
        raise argparse.ArgumentTypeError("shard must be i/n, 1 <= i <= n")
    return n, count


def arguments():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("paths", nargs="*", help="file or directory names relative to test/")
    parser.add_argument("--all", action="store_true", help="select the whole suite instead of smoke tests")
    parser.add_argument("--suite", default=Path("tests/test262"), type=Path)
    parser.add_argument("--build", default=Path("build"), type=Path)
    parser.add_argument("--engine", choices=("host", "cli", "rt"), default="host")
    parser.add_argument("--no-jit", action="store_true", help="force interpreter dispatch")
    parser.add_argument("--feature", action="append", help="select any of these feature tags")
    parser.add_argument("--mode", choices=("sloppy", "strict", "module", "raw"))
    parser.add_argument("--shard", type=parse_shard, help="file partition i/n (one-based)")
    parser.add_argument("--jobs", type=int, default=min(4, os.cpu_count() or 1))
    parser.add_argument("--timeout", type=float, default=5.0, help="seconds per subprocess")
    parser.add_argument("--report", type=Path, help="write JSON results, including skips and failures")
    parser.add_argument("--baseline", type=Path, help="check for regressions against a previous JSON report")
    parser.add_argument("--list", action="store_true", help="show selected cases without running")
    parser.add_argument("--verbose", action="store_true")
    opt = parser.parse_args()
    if opt.jobs < 1 or not 0 < opt.timeout < float("inf"):
        parser.error("--jobs and --timeout must be positive")
    if opt.paths and opt.all:
        parser.error("choose paths or --all")
    if opt.no_jit and opt.engine == "rt":
        parser.error("xjs-rt is already interpreter-only")
    opt.suite = opt.suite.resolve()
    opt.build = opt.build.resolve()
    if not (opt.suite / "test").is_dir() or not (opt.suite / "harness/assert.js").is_file():
        parser.error("missing Test262. Run git submodule update --init --depth 1 -- tests/test262")
    tools = {"host": ["test262-host"], "cli": ["xjs"], "rt": ["xjs", "xjs-rt"]}
    if not opt.list:
        for exe in tools[opt.engine]:
            if not os.access(opt.build / exe, os.X_OK):
                parser.error(f"missing {opt.build / exe}. See docs/test262.md")
        # Record the engine actually built, including default interpreter builds.
        if opt.engine != "rt" and not opt.no_jit:
            executable = opt.build / tools[opt.engine][0]
            info = subprocess.run([executable, "--build-info"], text=True,
                                  capture_output=True, timeout=opt.timeout)
            if info.returncode or not re.search(r"\bjit=(none|arm32|arm64)\b", info.stdout):
                parser.error(f"cannot identify backend of {executable}. Rebuild before testing")
            opt.no_jit = "jit=none" in info.stdout.split()
    if opt.report and (opt.list or opt.suite in opt.report.resolve().parents):
        parser.error("choose a report outside the suite and omit --list")
    if opt.baseline and (opt.list or (opt.report and opt.baseline.resolve() == opt.report.resolve())):
        parser.error("choose a different --report from --baseline and omit --list")
    return opt


def revision(folder):
    if not (folder / ".git").exists():
        return None
    result = subprocess.run(["git", "-C", folder, "rev-parse", "HEAD"],
                            capture_output=True, text=True)
    return result.stdout.strip() if result.returncode == 0 else None


def baseline_status(path, profile, tests):
    """Compare exact variant sets so dropping a file cannot hide a regression."""
    if not profile["test262"]:
        raise ValueError("--baseline requires a Test262 git checkout")
    data = json.loads(path.read_text())
    if not isinstance(data, dict) or not isinstance(data.get("results"), list):
        raise ValueError("invalid baseline report")
    for field, value in profile.items():
        if data.get(field) != value:
            raise ValueError(f"baseline mismatch: {field} must be {value}")
    try:
        states = {(r["path"], r["mode"]): r["status"] for r in data["results"]}
    except (KeyError, TypeError) as exc:
        raise ValueError("invalid baseline result") from exc
    if len(states) != len(data["results"]) or states.keys() != {(c.path, c.mode) for c in tests}:
        raise ValueError("baseline mismatch: select the same files and modes")
    return states


def regression(previous, current):
    # Never hide an unreliable run, even if the old build also crashed.
    if current in {"crash", "timeout", "harness", "error"}:
        return True
    if current == previous or current == "pass":
        return False
    if current == "fail" and previous in {"oom", "limit", "crash", "timeout", "harness", "error"}:
        return False
    return True


def main():
    options = arguments()
    started = time.monotonic()
    files = selected(options)
    # Validate every selected frontmatter block before starting processes.
    tests = list(cases(options, files))
    if not tests:
        raise ValueError("no matching test variants")
    pending = iter(tests)
    counts, reasons = Counter(), Counter()
    names, records = set(), []
    shown = total = 0
    rev = revision(options.suite)
    profile = {"test262": rev, "engine": options.engine,
               "jit": options.engine != "rt" and not options.no_jit}
    previous = baseline_status(options.baseline, profile, tests) if options.baseline else {}
    regressions = recovered = 0
    if not options.list:
        print(f"Test262 {rev or options.suite} / {options.engine}"
              f"{' --no-jit' if options.no_jit else ''} / {options.jobs} workers", flush=True)
    with ThreadPoolExecutor(options.jobs) as pool:
        while batch := list(islice(pending, 512)):
            results = (map(lambda c: Result("skip" if c.skip else "list", detail=c.skip), batch)
                       if options.list else pool.map(partial(run, options=options), batch))
            for case, result in zip(batch, results):
                total += 1
                names.add(case.path)
                counts[result.status] += 1
                message = " ".join(result.detail.split())[:600]
                if result.status == "skip":
                    reasons[result.detail] += 1
                prior = previous.get((case.path, case.mode))
                worse = bool(previous) and regression(prior, result.status)
                if worse:
                    regressions += 1
                if prior and prior != "pass" and result.status == "pass":
                    recovered += 1
                if options.report:
                    row = {"path": case.path, "mode": case.mode, "status": result.status}
                    if result.phase:
                        row["phase"] = result.phase
                    if previous and prior != result.status:
                        row["previous"] = prior
                    if message:
                        row["detail"] = message
                    records.append(row)
                failed = worse if previous else result.status not in ("pass", "list", "skip")
                if options.list or options.verbose or (failed and shown < 12):
                    label = f"{prior}->{result.status}" if previous and prior != result.status else result.status
                    print(f"{label:8} {case.mode:6} {case.path} {message}".rstrip())
                    if failed:
                        shown += 1
            if total % 4096 == 0 and not options.list:
                print(f"{total} variants in {time.monotonic() - started:.1f}s: {dict(counts)}", flush=True)
    if previous:
        print(f"Compared to {options.baseline}: {regressions} regressions, {recovered} new passes")
    print(f"{len(names)} files, {total} variants: {dict(counts)}")
    if reasons:
        print(f"Skipped by reason: {dict(reasons)}")
    if options.report:
        data = {**profile, "jobs": options.jobs, "timeout": options.timeout,
                "command": sys.argv, "seconds": round(time.monotonic() - started, 3),
                "files": len(names), "variants": total, "counts": counts, "skips": reasons,
                "results": records}
        if previous:
            data.update(regressions=regressions, new_passes=recovered)
        options.report.parent.mkdir(parents=True, exist_ok=True)
        options.report.write_text(json.dumps(data, ensure_ascii=False, indent=1) + "\n")
    if options.list:
        return 0
    if total == counts["skip"]:
        raise ValueError("all selected test variants were skipped")
    if previous:
        return int(regressions > 0)
    return int(total != counts["pass"] + counts["skip"])


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError) as exc:
        print(f"Test262: {exc}", file=sys.stderr)
        sys.exit(2)
