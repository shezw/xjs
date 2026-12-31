#!/usr/bin/env bash
# XJS vs QuickJS vs Node(V8) Same-Machine Benchmark & Semantic Verification Harness
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${XJS_BUILD_DIR:-$ROOT/build}"
XJS="$BUILD_DIR/xjs"
XJS_SZ="$BUILD_DIR/xjs_sz"
XJS_RT="$BUILD_DIR/xjs-rt"
QJS="${QJS:-$ROOT/bench/quickjs/qjs}"
CASES_DIR="$ROOT/bench/cases"

if [[ ! -x "$XJS" ]]; then
    echo "Missing $XJS — build xjs first." >&2
    exit 1
fi
if [[ ! -x "$QJS" ]]; then
    echo "Missing $QJS — build projects/xjs/bench/quickjs first." >&2
    exit 1
fi

python3 - "$XJS" "$XJS_SZ" "$XJS_RT" "$QJS" "$CASES_DIR" <<'PY'
import glob, json, math, os, re, statistics, subprocess, sys, tempfile
from pathlib import Path

xjs, xjs_sz, xjs_rt, qjs, cases_dir = sys.argv[1:6]
info = subprocess.check_output([xjs, "--build-info"], text=True).strip()
if not re.search(r"\bjit=(none|arm32|arm64)\b", info):
    sys.exit("Cannot identify XJS build. Rebuild with make.")
native = "jit=none" not in info and os.getenv("XJS_DISABLE_JIT") != "1"
node = os.getenv("XJS_BENCH_NODE", "1" if native else "0") == "1"
baseline = os.getenv("XJS_BENCH_BASELINE")
runs = int(os.getenv("XJS_BENCH_RUNS", "7"))
method = os.getenv("XJS_BENCH_STAT", "median")
if runs < 1 or method not in ("median", "best"):
    sys.exit("Use XJS_BENCH_RUNS >= 1 and XJS_BENCH_STAT=median or best")
aggregate = statistics.median if method == "median" else min
cases = sorted(glob.glob(os.path.join(cases_dir, "*.js")))
if not cases:
    sys.exit("No benchmark scripts found")
scratch = tempfile.TemporaryDirectory(prefix="xjs-compare-")
wrappers = Path(scratch.name)

def mach_text_bytes(path):
    try:
        out = subprocess.check_output(["size", "-m", path], text=True, stderr=subprocess.DEVNULL)
        m = re.search(r"Section (?:\(__TEXT,\s*)?__text\)?:\s+(\d+)", out)
        return int(m.group(1)) if m else 0
    except Exception:
        return 0

def wrapped_command(js_path, engine_kind):
    src = Path(js_path).read_text(encoding="utf-8")
    is_async = "const __done =" in src
    if engine_kind == "qjs":
        # QuickJS built-in std/os high-res timer
        tail = "await __done;\n" if is_async else ""
        wrapper = f"""
import * as os from 'os';
const __t0 = os.now();
{src}
{tail}const __t1 = os.now();
console.log("ENGINE_MS=" + (__t1 - __t0));
"""
        tmp = wrappers / "qjs.mjs"
        tmp.write_text(wrapper, encoding="utf-8")
        return [qjs, "--module", tmp]
    else:
        if is_async:
            wrapper = f"""
const {{ performance }} = require('perf_hooks');
const __t0 = performance.now();
{src}
process.once('beforeExit', () => {{
  const __t1 = performance.now();
  console.log("ENGINE_MS=" + (__t1 - __t0).toFixed(3));
}});
"""
        else:
            wrapper = f"""
const {{ performance }} = require('perf_hooks');
const __t0 = performance.now();
{src}
const __t1 = performance.now();
console.log("ENGINE_MS=" + (__t1 - __t0).toFixed(3));
"""
        tmp = wrappers / "node.cjs"
        tmp.write_text(wrapper, encoding="utf-8")
        return ["node", tmp]

def measure(command, prefix):
    run = subprocess.run(command, check=True, capture_output=True, text=True)
    lines = run.stdout.splitlines()
    readings = [float(line[len(prefix):]) for line in lines if line.startswith(prefix)]
    if len(readings) != 1 or not math.isfinite(readings[0]) or readings[0] <= 0:
        sys.exit(f"Invalid timer reading for {command}: {readings}")
    output = "\n".join(line for line in lines if not line.startswith(prefix))
    if not output:
        sys.exit(f"Missing result for {command}")
    return readings[0], output

print("=" * 104)
print(" [1] Binary Footprint Comparison (file and Mach-O __text sizes)")
print("=" * 104)
qjs_lib = os.path.join(os.path.dirname(qjs), "libquickjs.a")
qjs_core_o = os.path.join(os.path.dirname(qjs), ".obj", "quickjs.o")
for label, path in [
    ("xjs-rt (bytecode interpreter)", xjs_rt),
    ("xjs_sz (size-optimized CLI)", xjs_sz),
    ("xjs    (timed CLI)", xjs),
    ("qjs    (QuickJS CLI)", qjs),
]:
    fsz = os.path.getsize(path)
    tsz = mach_text_bytes(path)
    print(f"  {label:<36} | file = {fsz:>9,} B ({fsz/1024:>6.1f} KiB) | __text = {tsz:>8,} B ({tsz/1024:>5.1f} KiB)")
if os.path.exists(qjs_core_o):
    csz = os.path.getsize(qjs_core_o)
    ctsz = mach_text_bytes(qjs_core_o)
    print(f"  {'quickjs.o (single object)':<36} | file = {csz:>9,} B ({csz/1024:>6.1f} KiB) | __text = {ctsz:>8,} B ({ctsz/1024:>5.1f} KiB)")
if os.path.exists(qjs_lib):
    lsz = os.path.getsize(qjs_lib)
    print(f"  {'libquickjs.a (static archive)':<36} | file = {lsz:>9,} B ({lsz/1024:>6.1f} KiB)")

print("\n" + "=" * 104)
print(f" [2] {info} / {method} of {runs} runs per case, milliseconds")
print("=" * 104)
engines = {"xjs_interp": "XJS interp", "qjs": "QuickJS"}
ratios = {"QJS/XJS": ("qjs", "xjs_interp")}
if baseline:
    engines["baseline"] = "Previous XJS"
    ratios["Previous/XJS"] = ("baseline", "xjs_interp")
if node:
    engines.update(v8_jitless="V8-Ign", v8_jit="V8 JIT")
    ratios["V8-Ign/XJS"] = ("v8_jitless", "xjs_interp")
if native:
    engines["xjs_jit"] = "XJS JIT"
    ratios["QJS/XJS (JIT)"] = ("qjs", "xjs_jit")
    if node:
        ratios["V8/XJS (JIT)"] = ("v8_jit", "xjs_jit")
columns = [*engines.values(), *ratios]
header = "  " + " | ".join(["Benchmark".ljust(25), *(v.rjust(13) for v in columns), "Check"])
print(header)
print("  " + "-" * (len(header) - 2))

results = {}
for case in cases:
    name = Path(case).stem
    commands = {"xjs_interp": [xjs, "--no-jit", "bench-file", case],
                "qjs": wrapped_command(case, "qjs")}
    if baseline:
        commands["baseline"] = [baseline, "--no-jit", "bench-file", case]
    if node:
        v8 = wrapped_command(case, "node")
        commands.update(v8_jitless=["node", "--jitless", v8[-1]], v8_jit=v8)
    if native:
        commands["xjs_jit"] = [xjs, "bench-file", case]
    samples = {key: [] for key in commands}
    output = None
    for i in range(runs):
        # Rotate engines across positions, then reverse the next block.
        order = list(commands)
        block, offset = divmod(i, len(order))
        if block % 2:
            order.reverse()
        for key in order[offset:] + order[:offset]:
            marker = "ENGINE_MS=" if key == "qjs" or key.startswith("v8_") else "XJS_EXEC_MS="
            ms, current = measure(commands[key], marker)
            if output is not None and output != current:
                sys.exit(f"{name}: {key} output mismatch {current!r}, expected {output!r}")
            output = current
            samples[key].append(ms)
    times = {k: aggregate(v) for k, v in samples.items()}
    results[name] = dict(times, output=output, samples=samples, statistic=method)
    fields = [f"{times[k]:13.2f}" for k in engines]
    fields += [f"{times[a]/times[b]:12.2f}x" for a, b in ratios.values()]
    print("  " + " | ".join([name.ljust(25), *fields, f"OK ({output})"]), flush=True)

report = os.getenv("XJS_BENCH_JSON")
if report:
    Path(report).write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")
print(f"\n[Verification] All {len(results)} outputs match across {', '.join(engines.values())}.")
PY
