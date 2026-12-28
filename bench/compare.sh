#!/usr/bin/env bash
# XJS vs QuickJS vs Node(V8) Same-Machine Benchmark & Semantic Verification Harness
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${XJS_BUILD_DIR:-$ROOT/build}"
XJS="$BUILD_DIR/xjs"
XJS_SZ="$BUILD_DIR/xjs_sz"
XJS_RT="$BUILD_DIR/xjs-rt"
QJS="$ROOT/bench/quickjs/qjs"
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
import glob, os, re, subprocess, sys, tempfile, time
from pathlib import Path

xjs, xjs_sz, xjs_rt, qjs, cases_dir = sys.argv[1:6]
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

def run_timed(cmd, runs=3):
    best_ms = 1e18
    last_out = ""
    for _ in range(runs):
        t0 = time.perf_counter()
        p = subprocess.run(cmd, check=True, capture_output=True, text=True)
        t1 = time.perf_counter()
        ms = (t1 - t0) * 1000.0
        if ms < best_ms:
            best_ms = ms
        last_out = p.stdout.strip()
    return best_ms, last_out

def run_xjs_internal(path, runs=3):
    best_ms = 1e18
    val = None
    for _ in range(runs):
        p = subprocess.run([xjs, "bench-file", path], check=True, capture_output=True, text=True)
        lines = [ln.strip() for ln in p.stdout.strip().splitlines() if ln.strip()]
        ms_line = [ln for ln in lines if ln.startswith("XJS_EXEC_MS=")]
        val_lines = [ln for ln in lines if not ln.startswith("XJS_EXEC_MS=")]
        ms = float(ms_line[0].split("=")[1])
        if ms < best_ms:
            best_ms = ms
        current = "\n".join(val_lines)
        if val is not None and current != val:
            sys.exit(f"Output changed between runs of {p.args}")
        val = current
    return best_ms, val

def run_engine_wrapped(engine_cmd, js_path, engine_kind, runs=3):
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
        cmd = [qjs, "--module", tmp]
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
        cmd = engine_cmd + [tmp]

    best_ms = 1e18
    val = None
    for _ in range(runs):
        p = subprocess.run(cmd, check=True, capture_output=True, text=True)
        lines = [ln.strip() for ln in p.stdout.strip().splitlines() if ln.strip()]
        ms_line = [ln for ln in lines if ln.startswith("ENGINE_MS=")]
        val_lines = [ln for ln in lines if not ln.startswith("ENGINE_MS=")]
        ms = float(ms_line[0].split("=")[1])
        if ms < best_ms:
            best_ms = ms
        current = "\n".join(val_lines)
        if val is not None and current != val:
            sys.exit(f"Output changed between runs of {p.args}")
        val = current
    return best_ms, val

print("=" * 104)
print(" [1] Binary Footprint Comparison (file and Mach-O __text sizes)")
print("=" * 104)
qjs_lib = os.path.join(os.path.dirname(qjs), "libquickjs.a")
qjs_core_o = os.path.join(os.path.dirname(qjs), ".obj", "quickjs.o")
for label, path in [
    ("xjs-rt (bytecode interpreter)", xjs_rt),
    ("xjs_sz (compiler, VM and JIT)", xjs_sz),
    ("qjs    (QuickJS official binary)", qjs),
]:
    fsz = os.path.getsize(path)
    tsz = mach_text_bytes(path)
    print(f"  {label:<36} | file = {fsz:>9,} B ({fsz/1024:>6.1f} KiB) | __text = {tsz:>8,} B ({tsz/1024:>5.1f} KiB)")
if os.path.exists(qjs_core_o):
    csz = os.path.getsize(qjs_core_o)
    ctsz = mach_text_bytes(qjs_core_o)
    print(f"  {'quickjs.o (core only, no Intl/lib)':<36} | file = {csz:>9,} B ({csz/1024:>6.1f} KiB) | __text = {ctsz:>8,} B ({ctsz/1024:>5.1f} KiB)")
if os.path.exists(qjs_lib):
    lsz = os.path.getsize(qjs_lib)
    print(f"  {'libquickjs.a (static archive)':<36} | file = {lsz:>9,} B ({lsz/1024:>6.1f} KiB)")

print("\n" + "=" * 104)
print(" [2] Same-Machine Execution & Exact Output Verification (best of 3 runs, internal VM timer)")
print("=" * 104)
hdr = f"  {'Benchmark':<20} | {'XJS (ms)':>9} | {'QJS (ms)':>9} | {'V8-Ign':>9} | {'V8-JIT':>9} | {'vs QJS':>8} | {'vs V8-Ign':>9} | {'Check'}"
print(hdr)
print("  " + "-" * (len(hdr) - 2))

all_ok = True
for c in cases:
    name = os.path.basename(c).replace(".js", "")
    x_ms, x_val = run_xjs_internal(c)
    q_ms, q_val = run_engine_wrapped([qjs], c, "qjs")
    i_ms, i_val = run_engine_wrapped(["node", "--jitless"], c, "node")
    v_ms, v_val = run_engine_wrapped(["node"], c, "node")

    ok = (x_val == q_val == i_val == v_val)
    if not ok:
        all_ok = False
    vs_qjs = q_ms / x_ms if x_ms > 0 else 0.0
    vs_ign = i_ms / x_ms if x_ms > 0 else 0.0
    status = f"OK ({x_val})" if ok else f"MISMATCH x={x_val} q={q_val} v={v_val}"
    print(f"  {name:<20} | {x_ms:>9.2f} | {q_ms:>9.2f} | {i_ms:>9.2f} | {v_ms:>9.2f} | {vs_qjs:>7.2f}x | {vs_ign:>8.2f}x | {status}")

if not all_ok:
    sys.exit(1)
print("\n[Verification] All benchmark outputs match across XJS, QuickJS, and Node/V8!")
PY
