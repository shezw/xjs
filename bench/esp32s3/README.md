<!--
    XJS Engine
    bench/esp32s3/README.md    2026-12-31

     ______     __  __     ______     ______     __     __
    /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
    \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
     \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
      \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com

    @link    : https://github.com/shezw/xjs
    @author  : shezw
    @email   : hello@shezw.com
-->

# ESP32-S3 Opt-In Standalone Benchmark Harness (XJS C11 vs QuickJS 2026-06-04)

Opt-in ESP-IDF v5.5+ benchmark comparing **100% standalone native XJS** (`XJS_NO_JIT=1`, `include/xjs.h` + `include/xjs_stdlib.h`, **zero QuickJS files**) against a separate **standalone QuickJS `2026-06-04`** firmware on 240 MHz Xtensa LX7 (`esp32s3`, `-O3 -fwrapv`).

Disabled by default in top-level `Makefile`. Enable with `ENABLE_ESP32S3_BENCH=1` and provide `IDF_PATH` (after sourcing `$IDF_PATH/export.sh`).

## Standalone Firmware Targets

| `BENCH_MODE` | Sources Linked | Purpose |
|---|---|---|
| `xjs` (default) | `src/xjs.c` + `src/xjs_stdlib.c` + `src/xjs_stdlib_extra.c` | Pure standalone native XJS firmware (0 QuickJS files). Runs the 4 standard suites (`mcu15`, `hot10`, `bind14`, `desk15`), plus optional external app bundles when `XJS_WITH_EXT_APPS=1` is configured. |
| `xjs_core` | `src/xjs.c` only | Minimal core C11 compiler + register VM + `.xjb` AOT runtime footprint (`hot10` + `.xjb` roundtrip). |
| `qjs` | `bench/quickjs/{quickjs,libregexp,libunicode,cutils,dtoa}.c` | Pure standalone QuickJS `2026-06-04` firmware (0 XJS files). Runs the exact same suites via native `quickjs.h`. |

`run_esp32s3.sh sizes` audits the compiled `xjs` and `xjs_core` ELF symbol tables to assert zero `JS_*` or `lre_*` symbols are present.

## Hardware & Memory Configuration

- Tuned symmetrically for 240 MHz ESP32-S3 (`64 KiB` / `64 B` DCache, `32 KiB` ICache, DIO 80 MHz Flash, 8 MiB Octal 80 MHz PSRAM, `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=65536`, `CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL=32768`).
- Places hot XJS dispatch and shape/slot helpers in zero-wait-state 240 MHz `.iram1.xjs` / `.dram1.xjs` while keeping full standalone `xjs` `.bin` smaller than QuickJS (`911.4 KiB` / `933,248 B` vs `923.6 KiB` / `945,728 B`).
- Pins a lightweight UART0 listener (`download`, `reboot`, `status`) to Core 1 so Core 0 runs benchmarks with zero interference.

## Commands

```bash
# Required: source ESP-IDF v5.5+ environment so IDF_PATH and idf.py are set
make bench-esp32s3 ENABLE_ESP32S3_BENCH=1 IDF_PATH="$IDF_PATH"

# Optional: include external JS application bundles (never stored in XJS repo)
XJS_WITH_EXT_APPS=1 XJS_EXT_APPS_DIR=/path/to/ext-apps \
  ./bench/esp32s3/run_esp32s3.sh build-all

# Compare captured serial logs from standalone xjs and standalone qjs runs
./bench/esp32s3/run_esp32s3.sh compare-logs xjs_esp32s3.log qjs_esp32s3.log
```
