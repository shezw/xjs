<!--
    XJS Engine
    README.md    2026-12-27
     ______     __  __     ______     ______     __     __
    /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
    \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
     \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
      \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com

    @link    : https://shezw.com
    @author  : shezw
    @email   : hello@shezw.com
-->

# XJS

A lightweight, high-performance JavaScript engine written in **CX**, designed to bridge the gap between **QuickJS** and **V8** for **Aster** (embedded 8 MiB targets & desktop browser **Spica**).

## Highlights

- **64-bit NaN-boxing + 32-bit Register Bytecode VM** (`src/vm.cx`, `src/bytecode.cx`, `src/value.cx`) with native `i32` fast paths, Shape + Monomorphic Inline Caches (own slots & prototype methods/accessors), Open/Close Upvalue closures, ES Modules, `Promise` + `async/await` + host-driven microtasks.
- **Explicit Host Memory Budget & Cycle Collection** (`src/mem.cx`, `src/heap.cx`): zero hidden global pools, custom allocator hooks (`XjsMem`), mark-sweep GC with free-list slot reuse, and host `gc_mark` trial-deletion cycle collection.
- **Pure-CX Baseline JIT Backends** (`src/jit_arm64.cx`, `src/jit_arm32.cx`): zero external dependencies, OSR hot loops, native direct/closure calls, monomorphic IC specialization, `JsArray` & `TypedArray` inline access, and exact register-level deopt bailout.
- **AOT Bytecode Runtime (`xjs-rt`)** (`src/runtime_main.cx`): parser-free `.xjb` bytecode runtime for constrained embedded targets, plus lock-free `SharedModule` sharing & `TransferBin` cross-worker ownership transfer (`src/worker.cx`).
- **C11 Embeddable ABI & QuickJS Compatibility Bridge** (`include/xjs.h`, `src/capi.cx`, `bridge/qjs_compat/`): drop-in compatibility layer powering Aster and Spica with smaller binary footprint (`7.8 MB` vs `8.6 MB` on macOS Spica) and lower peak heap.

## Repository Layout

```text
xjs/
├── cx.toml                   # CX package manifest (xjs & xjs-rt targets)
├── include/                  # C11 embedding headers (xjs.h, xjs_stdlib.h, xjs_jit_mem.h)
├── src/                      # Pure-CX engine core (compiler, VM, GC, JSON, modules, ARM64/ARM32 JIT) + C stdlib
├── bridge/qjs_compat/        # Drop-in QuickJS C API compatibility shim for Aster / Spica
├── tests/                    # C host ABI tests, stdlib tests, and ESM fixture modules
├── bench/                    # Cross-engine benchmark cases & comparison runner
└── docs/xjs-spec.md          # Architecture spec & phased roadmap
```

## Verified Benchmarks (Aster + macOS ARM64, vs QuickJS)

| Workload | QuickJS | XJS + ARM64 JIT | Speedup |
|---|---:|---:|---:|
| `closure_hof_20k` | 1.22 ms | 0.14 ms | **8.76x** |
| `arith_loop_2M` | 85.08 ms | 14.06 ms | **6.05x** |
| `obj_prop_50k` | 2.45 ms | 0.90 ms | **2.72x** |
| `fib_rec_32` | 173.83 ms | 66.78 ms | **2.60x** |
| `dom_500_nodes` | 8.43 ms | 3.96 ms | **2.13x** |
| `json_roundtrip_10x` | 9.13 ms | 6.96 ms | **1.31x** |
| `class_method_30k` | 1.88 ms | 1.66 ms | **1.13x** |
| `regex_replace_200x` | 9.07 ms | 9.09 ms | **1.00x** |

Across 16 reachable real-world websites in Aster headless Cairo: **16/16 pass**, **0 crashes / 0 leaks**, **1.41x faster total CPU** (14.34s vs 20.28s), and **~22% lower average peak heap**.

## Building

Requires the CX compiler (`cxc2`) and a C11 compiler (`clang` / `gcc`).

Emit C & build the embeddable static library (`libxjs.a`):

```bash
cxc2 emit-c src/capi.cx --root src -o build/libxjs.c
# Export public xjs_* symbols, then compile:
clang -O3 -DNDEBUG -Iinclude -Isrc -I<cx-runtime-include> -c build/libxjs.c -o build/libxjs.o -w
ar rcs build/libxjs.a build/libxjs.o
```
