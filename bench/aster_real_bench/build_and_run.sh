#!/usr/bin/env bash
# XJS Engine
# bench/aster_real_bench/build_and_run.sh    2026-12-31
#  ______     __  __     ______     ______     __     __
# /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
# \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
#  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
#   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
# @link    : https://github.com/shezw/xjs
# @author  : shezw
# @email   : hello@shezw.com

# Opt-in Aster C11 Engine + Roman 2D benchmark.
# Required environment variables:
#   ASTER_SRC       - Path to Aster C11 source root (containing include/ and platform/posix/)
#   ASTER_LIB_DIR   - Path to built Aster runtime static archives (libaster_view.a, etc.)
#   ASTER_FONT_PATH - Path to a TTF font file for AsterView text layout
# Optional environment variables:
#   ICU_PREFIX       - Path to ICU installation prefix on macOS (containing lib/libicuuc.dylib)
#   XJS_EXT_APPS_DIR - Optional external JS app bundles directory (enables XJS_WITH_EXT_APPS=1)

set -euo pipefail

missing=()
[[ -z "${ASTER_SRC:-}" ]]       && missing+=("ASTER_SRC")
[[ -z "${ASTER_LIB_DIR:-}" ]]   && missing+=("ASTER_LIB_DIR")
[[ -z "${ASTER_FONT_PATH:-}" ]] && missing+=("ASTER_FONT_PATH")
if [[ "$(uname -s)" == "Darwin" && -z "${ICU_PREFIX:-}" ]]; then
    missing+=("ICU_PREFIX")
fi
if (( ${#missing[@]} > 0 )); then
    echo "ERROR: Aster engine benchmark is opt-in. Missing required variable(s): ${missing[*]}" >&2
    echo "Example: make bench-aster ENABLE_ASTER_BENCH=1 ASTER_SRC=... ASTER_LIB_DIR=... ASTER_FONT_PATH=... [ICU_PREFIX=...]" >&2
    exit 2
fi

HERE="$(cd "$(dirname "$0")" && pwd)"
XJS_ROOT="$(cd "$HERE/../.." && pwd)"
OUT_DIR="$XJS_ROOT/build/aster_real_bench"
ASSETS_DIR="$OUT_DIR/app_assets"

rm -rf "$OUT_DIR"
mkdir -p "$ASSETS_DIR"
cp "$ASTER_FONT_PATH" "$ASSETS_DIR/bench-font.ttf"
printf '<!doctype html><html><body><div id="app"></div></body></html>\n' > "$ASSETS_DIR/index.html"

EXT_FLAGS=()
if [[ -n "${XJS_EXT_APPS_DIR:-}" ]]; then
    python3 "$XJS_ROOT/bench/gen_real_app_bundles.py" \
        --apps-dir "$XJS_EXT_APPS_DIR" \
        --out "$OUT_DIR/ext_app_bundles_gen.h"
    EXT_FLAGS=("-DXJS_WITH_EXT_APPS=1" "-DXJS_EXT_APP_BUNDLES_HEADER=\"$OUT_DIR/ext_app_bundles_gen.h\"")
fi

ASTER_ARCHIVES=(
  "$ASTER_LIB_DIR/libaster_view.a"
  "$ASTER_LIB_DIR/libaster_posix.a"
  "$ASTER_LIB_DIR/libaster_text.a"
  "$ASTER_LIB_DIR/libaster_icu_bidi.a"
  "$ASTER_LIB_DIR/libaster_unibreak.a"
  "$ASTER_LIB_DIR/libaster_brotli.a"
  "$ASTER_LIB_DIR/libaster_svg_drawing.a"
  "$ASTER_LIB_DIR/libaster_graphics.a"
  "$ASTER_LIB_DIR/libaster_svg_document.a"
  "$ASTER_LIB_DIR/libaster_css.a"
  "$ASTER_LIB_DIR/libaster_html.a"
  "$ASTER_LIB_DIR/libaster_unicode.a"
  "$ASTER_LIB_DIR/libaster_dtoa.a"
  "$ASTER_LIB_DIR/libaster_canvas.a"
  "$ASTER_LIB_DIR/libaster_bitmap.a"
  "$ASTER_LIB_DIR/libaster_png.a"
  "$ASTER_LIB_DIR/libaster_png_inflate.a"
  "$ASTER_LIB_DIR/libjpeg-turbo/libjpeg.a"
  "$ASTER_LIB_DIR/libwebp/libwebpdecoder.a"
  "$ASTER_LIB_DIR/libaster_icu_bidi_properties.a"
  "$ASTER_LIB_DIR/libaster_expat.a"
  "$ASTER_LIB_DIR/libaster_svg_geometry.a"
  "$ASTER_LIB_DIR/libaster_geometry.a"
  "$ASTER_LIB_DIR/libaster.a"
  "$ASTER_LIB_DIR/libaster_miniz.a"
)

if [[ "$(uname -s)" == "Darwin" ]]; then
    SYS_LIBS=(
      "$ICU_PREFIX/lib/libicuuc.dylib"
      "$ICU_PREFIX/lib/libicui18n.dylib"
      -framework Metal -framework Foundation -framework QuartzCore -framework IOSurface -framework OpenGL
      -lpthread -lm
    )
    DEAD_STRIP=(-Wl,-dead_strip)
else
    SYS_LIBS=(-licuuc -licui18n -lpthread -lm)
    DEAD_STRIP=(-Wl,--gc-sections)
fi

make -C "$XJS_ROOT" build/libxjs.a build/bench-quickjs.o

# 1) Compile & link 100% Standalone Native XJS (--no-jit) + Real Aster C11 Engine
cc -O3 -std=c11 -fwrapv -D_GNU_SOURCE -D_DARWIN_C_SOURCE -DNDEBUG -DXJS_NO_JIT=1 \
   -DBENCH_ENGINE_XJS=1 -DBENCH_ENGINE_QJS=0 ${EXT_FLAGS[@]+"${EXT_FLAGS[@]}"} \
   -I"$XJS_ROOT/include" -I"$XJS_ROOT/src" -I"$XJS_ROOT/bench/esp32s3/main" \
   -I"$ASTER_SRC/include" -I"$ASTER_SRC/platform/posix" \
   -c "$HERE/aster_real_project_bench.c" -o "$OUT_DIR/aster_bench_xjs.o"

cc -O3 -std=c11 -fwrapv -D_GNU_SOURCE -D_DARWIN_C_SOURCE -DNDEBUG -DXJS_NO_JIT=1 \
   -I"$XJS_ROOT/include" -I"$XJS_ROOT/src" \
   -c "$XJS_ROOT/src/xjs_stdlib.c" -o "$OUT_DIR/xjs_stdlib.o"

cc -O3 -std=c11 -fwrapv -D_GNU_SOURCE -D_DARWIN_C_SOURCE -DNDEBUG -DXJS_NO_JIT=1 \
   -I"$XJS_ROOT/include" -I"$XJS_ROOT/src" \
   -c "$XJS_ROOT/src/xjs_stdlib_extra.c" -o "$OUT_DIR/xjs_stdlib_extra.o"

c++ -O3 -DNDEBUG "${DEAD_STRIP[@]}" \
   "$OUT_DIR/aster_bench_xjs.o" "$OUT_DIR/xjs_stdlib.o" "$OUT_DIR/xjs_stdlib_extra.o" \
   "$XJS_ROOT/build/libxjs.a" "${ASTER_ARCHIVES[@]}" "${SYS_LIBS[@]}" \
   -o "$OUT_DIR/aster_real_bench_xjs"

if nm "$OUT_DIR/aster_real_bench_xjs" | grep -qE " [TtDdBbSs] (_?JS_NewRuntime|_?JS_Eval|_?lre_compile)"; then
    echo "ERROR: Independence violation in aster_real_bench_xjs!" >&2
    exit 1
fi

# 2) Compile & link QuickJS (2026-06-04) + Real Aster C11 Engine
cc -O3 -std=gnu11 -fwrapv -D_GNU_SOURCE -D_DARWIN_C_SOURCE -DNDEBUG \
   -DBENCH_ENGINE_XJS=0 -DBENCH_ENGINE_QJS=1 ${EXT_FLAGS[@]+"${EXT_FLAGS[@]}"} \
   -I"$XJS_ROOT/bench/quickjs" -I"$XJS_ROOT/bench/esp32s3/main" \
   -I"$ASTER_SRC/include" -I"$ASTER_SRC/platform/posix" \
   -c "$HERE/aster_real_project_bench.c" -o "$OUT_DIR/aster_bench_qjs.o"

cc -O3 -std=gnu11 -fwrapv -D_GNU_SOURCE -D_DARWIN_C_SOURCE -DNDEBUG \
   -I"$XJS_ROOT/bench/quickjs" -c "$XJS_ROOT/bench/quickjs/libunicode.c" -o "$OUT_DIR/qjs_libunicode.o"
cc -O3 -std=gnu11 -fwrapv -D_GNU_SOURCE -D_DARWIN_C_SOURCE -DNDEBUG \
   -I"$XJS_ROOT/bench/quickjs" -c "$XJS_ROOT/bench/quickjs/libregexp.c" -o "$OUT_DIR/qjs_libregexp.o"

c++ -O3 -DNDEBUG "${DEAD_STRIP[@]}" \
   "$OUT_DIR/aster_bench_qjs.o" "$XJS_ROOT/build/bench-quickjs.o" \
   "$OUT_DIR/qjs_libunicode.o" "$OUT_DIR/qjs_libregexp.o" \
   "${ASTER_ARCHIVES[@]}" "${SYS_LIBS[@]}" \
   -o "$OUT_DIR/aster_real_bench_qjs"

SAMPLES="${1:-5}"
LOOPS="${2:-4}"
"$OUT_DIR/aster_real_bench_xjs" "$ASSETS_DIR" "$SAMPLES" "$LOOPS" > "$OUT_DIR/xjs.txt"
"$OUT_DIR/aster_real_bench_qjs" "$ASSETS_DIR" "$SAMPLES" "$LOOPS" > "$OUT_DIR/qjs.txt"

python3 - "$OUT_DIR/xjs.txt" "$OUT_DIR/qjs.txt" <<'PY'
import math, sys

xl = [l.strip().split("|") for l in open(sys.argv[1]) if l.strip()]
ql = [l.strip().split("|") for l in open(sys.argv[2]) if l.strip()]

print("\n=========================================================================================================================================")
print(" Real Aster C11 Browser/UI Engine + Roman 2D (240x280 ARGB32) Benchmark: Standalone Native XJS (no JIT) vs QuickJS 2026-06-04")
print("=========================================================================================================================================")
print(f"  {'Aster Workload':<30} | {'XJS JS+DOM':>10} | {'QJS JS+DOM':>10} | {'JS+DOM x':>8} | {'XJS E2E':>9} | {'QJS E2E':>9} | {'E2E x':>7} | {'XJS/QJS KiB':>13} | Nodes & Pixel/HTML Parity")
print("  " + "-" * 133)

js_ratios, e2e_ratios = [], []
for x, q in zip(xl, ql):
    name = x[0]
    if x[0] != q[0] or x[6] != q[6] or x[7] != q[7] or x[8] != q[8]:
        sys.exit(f"Parity mismatch on {name}: XJS={x[6:]} vs QJS={q[6:]}")
    x_js, x_tot, x_kb = float(x[1]), float(x[3]), float(x[4])
    q_js, q_tot, q_kb = float(q[1]), float(q[3]), float(q[4])
    jr = q_js / x_js
    tr = q_tot / x_tot
    js_ratios.append(jr)
    e2e_ratios.append(tr)
    kb_s = f"{x_kb:.0f}/{q_kb:.0f}"
    print(f"  {name:<30} | {x_js:>8.3f}ms | {q_js:>8.3f}ms | {jr:>7.2f}x | {x_tot:>7.3f}ms | {q_tot:>7.3f}ms | {tr:>6.2f}x | {kb_s:>13} | OK ({x[6]}n, pix={x[8][:12]})")

g_js = math.exp(sum(math.log(r) for r in js_ratios) / len(js_ratios))
g_tot = math.exp(sum(math.log(r) for r in e2e_ratios) / len(e2e_ratios))
print("  " + "-" * 133)
print(f"  {'GEOMEAN (' + str(len(xl)) + ' Workloads)':<30} |            |            | {g_js:>7.2f}x |           |           | {g_tot:>6.2f}x |")
PY
