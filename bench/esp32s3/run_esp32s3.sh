#!/usr/bin/env bash
# XJS Engine
# bench/esp32s3/run_esp32s3.sh    2026-12-30
#  ______     __  __     ______     ______     __     __
# /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
# \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
#  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
#   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
# @link    : https://github.com/shezw/xjs
# @author  : shezw
# @email   : hello@shezw.com

set -euo pipefail

BENCH_DIR="$(cd "$(dirname "$0")" && pwd)"
PSRAM_MODE="${PSRAM_MODE:-oct}" # oct | quad
XJS_WITH_EXT_APPS="${XJS_WITH_EXT_APPS:-0}"
ALL_MODES=(xjs_core xjs qjs)

cmd="${1:-build-all}"
if [[ "$cmd" != "sizes" && "$cmd" != "compare-logs" ]]; then
    if [[ -z "${IDF_PATH:-}" || ! -d "${IDF_PATH}" ]]; then
        echo "ERROR: ESP32-S3 benchmark is opt-in and requires IDF_PATH=<path to ESP-IDF v5.5+> (source export.sh first)." >&2
        exit 2
    fi
    if ! command -v idf.py >/dev/null 2>&1; then
        export PATH="$IDF_PATH/tools:$PATH"
    fi
    if ! command -v idf.py >/dev/null 2>&1; then
        echo "ERROR: idf.py not found in PATH (source \$IDF_PATH/export.sh before running ESP32-S3 builds)." >&2
        exit 2
    fi
    if [[ "$XJS_WITH_EXT_APPS" == "1" && -z "${XJS_EXT_APPS_DIR:-}" ]]; then
        echo "ERROR: XJS_WITH_EXT_APPS=1 requires XJS_EXT_APPS_DIR=<external apps dir>." >&2
        exit 2
    fi
fi

sdkconfig_args_for() {
    if [[ "$PSRAM_MODE" == "quad" ]]; then
        printf "sdkconfig.defaults;sdkconfig.psram_quad"
    else
        printf "sdkconfig.defaults"
    fi
}

build_mode() {
    local mode="$1"
    local bdir="$BENCH_DIR/build_${mode}"
    local sdk_defs
    sdk_defs="$(sdkconfig_args_for)"
    local extra_args=()
    if [[ "$XJS_WITH_EXT_APPS" == "1" ]]; then
        extra_args+=("-DXJS_WITH_EXT_APPS=1" "-DXJS_EXT_APPS_DIR=${XJS_EXT_APPS_DIR}")
    fi
    echo "==> Building standalone ESP32-S3 firmware mode='${mode}' (PSRAM_MODE=${PSRAM_MODE}) -> ${bdir}"
    idf.py -C "$BENCH_DIR" -B "$bdir" \
        -DBENCH_MODE="$mode" \
        -DSDKCONFIG="${bdir}/sdkconfig" \
        -DSDKCONFIG_DEFAULTS="$sdk_defs" \
        ${extra_args[@]+"${extra_args[@]}"} \
        build
}

report_sizes() {
    echo ""
    echo "============================================================================================================"
    echo " ESP32-S3 Xtensa LX7 Standalone Firmware & Compilation Unit Footprint (ESP-IDF v5.5.5, -O3)"
    echo "============================================================================================================"
    python3 - "$BENCH_DIR" <<'PY'
import glob, os, struct, sys

bench_dir = sys.argv[1]
modes = ["xjs_core", "xjs", "qjs"]

def parse_elf(path):
    data = open(path, "rb").read()
    if data[:4] != b"\x7fELF" or data[4] != 1:
        return {}, set()
    e_shoff, = struct.unpack_from("<I", data, 32)
    e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHH", data, 46)
    str_offset, str_size = struct.unpack_from("<II", data, e_shoff + e_shstrndx * e_shentsize + 16)
    shstr = data[str_offset:str_offset + str_size]
    secs = {}
    symtab = strtab = None
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        sh_name, sh_type, sh_flags, sh_addr, sh_offset, sh_size = struct.unpack_from("<IIIIII", data, off)
        name = shstr[sh_name:shstr.find(b"\x00", sh_name)].decode("utf-8", "replace")
        if sh_size > 0:
            secs[name] = (sh_size, sh_type, sh_flags)
        if name == ".symtab":
            symtab = (sh_offset, sh_size)
        elif name == ".strtab":
            strtab = data[sh_offset:sh_offset + sh_size]
    syms = set()
    if symtab and strtab:
        for pos in range(symtab[0], symtab[0] + symtab[1], 16):
            st_name, = struct.unpack_from("<I", data, pos)
            end = strtab.find(b"\x00", st_name)
            if end > st_name:
                syms.add(strtab[st_name:end].decode("utf-8", "replace"))
    return secs, syms

print(f"  {'Mode':<12} | {'App .bin':>10} | {'.flash.text':>11} | {'.flash.rodata':>13} | {'IRAM (.iram0)':>13} | {'DRAM (.data+.bss)':>17}")
print("  " + "-" * 88)
for m in modes:
    bdir = os.path.join(bench_dir, f"build_{m}")
    elf = os.path.join(bdir, f"xjs_esp32s3_{m}.elf")
    binp = os.path.join(bdir, f"xjs_esp32s3_{m}.bin")
    if not os.path.exists(elf):
        continue
    secs, syms = parse_elf(elf)
    if m.startswith("xjs"):
        leaked = [s for s in syms if s.startswith(("JS_NewRuntime", "JS_Eval", "lre_compile"))]
        if leaked:
            sys.exit(f"Independence violation in {m}: found QuickJS symbols {leaked[:5]}")
    ftext = secs.get(".flash.text", (0,))[0]
    fro = secs.get(".flash.rodata", (0,))[0] + secs.get(".flash.appdesc", (0,))[0]
    iram = sum(v[0] for k, v in secs.items() if k.startswith(".iram0"))
    dram = sum(v[0] for k, v in secs.items() if k.startswith(".dram0"))
    bsz = os.path.getsize(binp) if os.path.exists(binp) else 0
    print(f"  {m:<12} | {bsz:>10,} | {ftext:>11,} | {fro:>13,} | {iram:>13,} | {dram:>17,}")

print("\n  Per-Object Compilation Units (-O3 Xtensa LX7, verified 0 QuickJS symbols in XJS):")
obj_roots = [
    ("xjs_core", "xjs.c.obj"),
    ("xjs", "xjs.c.obj"),
    ("xjs", "xjs_stdlib.c.obj"),
    ("xjs", "xjs_stdlib_extra.c.obj"),
    ("qjs", "quickjs.c.obj"),
    ("qjs", "libregexp.c.obj"),
    ("qjs", "libunicode.c.obj"),
    ("qjs", "dtoa.c.obj"),
    ("qjs", "cutils.c.obj"),
]
for mode, suffix in obj_roots:
    matches = glob.glob(os.path.join(bench_dir, f"build_{mode}", "esp-idf/main/**/*" + suffix), recursive=True)
    if not matches:
        continue
    secs, _ = parse_elf(matches[0])
    text = sum(sz for k, (sz, ty, fl) in secs.items() if (fl & 0x2) and (fl & 0x4))
    ro = sum(sz for k, (sz, ty, fl) in secs.items() if (fl & 0x2) and not (fl & 0x4) and not (fl & 0x1))
    rw = sum(sz for k, (sz, ty, fl) in secs.items() if (fl & 0x2) and not (fl & 0x4) and (fl & 0x1))
    print(f"  [{mode:<8}] {suffix:<24} | .text={text:>8,} B | .rodata={ro:>8,} B | .data+.bss={rw:>5,} B | total={text+ro+rw:>8,} B")
PY
}

compare_logs() {
    local xlog="$1"
    local qlog="$2"
    python3 - "$xlog" "$qlog" <<'PY'
import math, sys

def load_results(path):
    suites = {}
    order = []
    for line in open(path, encoding="utf-8", errors="replace"):
        line = line.strip()
        if not line.startswith("RESULT|"):
            continue
        _, suite, case, us, peak, check = line.split("|", 5)
        if suite not in suites:
            suites[suite] = {}
            order.append(suite)
        suites[suite][case] = (int(us), int(peak), check)
    return order, suites

x_order, x_suites = load_results(sys.argv[1])
_, q_suites = load_results(sys.argv[2])

titles = {
    "mcu15": "[1] 15-Case MCU-Scaled Workloads (5 runs median)",
    "hot10": "[2] 10-Case Hot Paths Warm Native Function Calls (5 calls median)",
    "bind14": "[3] 14-Case Native Host Bindings (xjs.h native vs quickjs.h native, 1000 iters x 7 samples)",
    "desk15": "[4] 15-Case Full Unscaled Desktop Workloads on 8 MiB PSRAM (3 runs median)",
    "ext_apps": "[5] Opt-in External Application Bundles (3 sessions median)",
}

for s in x_order:
    if s not in q_suites:
        continue
    xc, qc = x_suites[s], q_suites[s]
    print("\n==========================================================================================================")
    print(" " + titles.get(s, s))
    print("==========================================================================================================")
    print(f"  {'Case':<24} | {'XJS ms':>10} | {'QJS ms':>10} | {'QJS/XJS':>8} | {'XJS KiB':>9} | {'QJS KiB':>9} | Check")
    print("  " + "-" * 96)
    logs = 0.0
    n = 0
    sum_x = sum_q = 0.0
    for case, (xus, xpk, xchk) in xc.items():
        if case not in qc:
            sys.exit(f"Missing case {case} in QuickJS suite {s}")
        qus, qpk, qchk = qc[case]
        if xchk == "OOM_8MB" or qchk == "OOM_8MB":
            if s != "desk15":
                sys.exit(f"Unexpected OOM in {s}/{case}: XJS={xchk!r} QJS={qchk!r}")
            xs = "OOM(8MB)" if xchk == "OOM_8MB" else f"{xus/1000.0:.3f}"
            qs = "OOM(8MB)" if qchk == "OOM_8MB" else f"{qus/1000.0:.3f}"
            print(f"  {case:<24} | {xs:>10} | {qs:>10} | {'N/A':>8} | {xpk/1024:>9.1f} | {qpk/1024:>9.1f} | 8MB limit")
            continue
        if xchk != qchk:
            sys.exit(f"Output/checksum mismatch in {s}/{case}: XJS={xchk!r} vs QJS={qchk!r}")
        xms = xus / 1000.0
        qms = qus / 1000.0
        ratio = qms / xms
        logs += math.log(ratio)
        n += 1
        sum_x += xms
        sum_q += qms
        short_chk = xchk if len(xchk) <= 28 else (xchk[:25] + "...")
        print(f"  {case:<24} | {xms:>10.3f} | {qms:>10.3f} | {ratio:>7.2f}x | {xpk/1024:>9.1f} | {qpk/1024:>9.1f} | OK ({short_chk})")
    gm = math.exp(logs / n)
    print("  " + "-" * 96)
    print(f"  {'SUM (' + str(n) + ' cases)':<24} | {sum_x:>10.3f} | {sum_q:>10.3f} | {sum_q/sum_x:>7.2f}x |")
    print(f"  {'GEOMEAN (QJS / XJS)':<24} |            |            | {gm:>7.2f}x | ({gm:.4f}x)")
PY
}

case "$cmd" in
    build)
        build_mode "${2:-xjs}"
        ;;
    build-all)
        for m in "${ALL_MODES[@]}"; do
            build_mode "$m"
        done
        report_sizes
        ;;
    sizes)
        report_sizes
        ;;
    compare-logs)
        compare_logs "$2" "$3"
        ;;
    *)
        echo "Usage: $0 {build [xjs|xjs_core|qjs] | build-all | sizes | compare-logs <xjs.log> <qjs.log>}" >&2
        exit 1
        ;;
esac
