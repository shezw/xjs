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

- **64-bit NaN-boxing + 32-bit Register Bytecode VM** (`src/vm.cx`, `src/bytecode.cx`, `src/value.cx`) with native `i32` fast paths, two-shape inline caches for own properties and guarded prototype lookups, Open/Close Upvalue closures, ES Modules, `Promise` + `async/await` + host-driven microtasks.
- **Explicit Host Memory Budget & Cycle Collection** (`src/mem.cx`, `src/heap.cx`): zero hidden global pools, custom allocator hooks (`XjsMem`), mark-sweep GC with free-list slot reuse, and host `gc_mark` trial-deletion cycle collection.
- **Pure-CX Baseline JIT Backends** (`src/jit_arm64.cx`, `src/jit_arm32.cx`): zero external dependencies, OSR hot loops, native direct/closure calls, guarded property access, `JsArray` & `TypedArray` inline access, and exact register-level deopt bailout.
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

## Building and verifying

The commands below run from `projects/xjs` in the CX checkout. Use the same
`cxc2` and C flags for both sides of a performance comparison.

```bash
mkdir -p build
CXC=${CXC:-../../cxc/build/cxc2}
flags=(-O3 -fwrapv -DNDEBUG -Iinclude -Isrc -I../../cxc0/runtime)
"$CXC" emit-c src/main.cx --root src -o build/xjs.c
"$CXC" emit-c src/runtime_main.cx --root src -o build/xjs-rt.c
"$CXC" emit-c src/capi.cx --shared --root src -o build/libxjs.c
clang "${flags[@]}" build/xjs.c -o build/xjs -lpthread -lm
clang "${flags[@]}" build/xjs-rt.c -o build/xjs-rt -lm
clang "${flags[@]}" -c build/libxjs.c -o build/libxjs.o
ar rcs build/libxjs.a build/libxjs.o

build/xjs selftest
build/xjs run tests/hot_paths.js
build/xjs --no-jit run tests/hot_paths.js
build/xjs compile tests/hot_paths.js build/hot.xjb
build/xjs-rt build/hot.xjb
```

Each run of the hot path test should print `hot paths passed`. The standalone
runtime executes bytecode without a JIT. On supported ARM64 targets the main
CLI uses the native backend by default. A host interrupt handler keeps
execution in the interpreter so that loop back edges can poll it.

The runtime reads XJB3 and XJB4. A module uses XJB4 only when it contains
the new instruction for JavaScript `+` or `+=` with a small integer literal.
Deploy the updated runtime before loading XJB4 files. Recompile old modules
that use string concatenation with integer literals to get the corrected
behavior. Older bytecode lost the distinction between addition and increment.

The following tests use a local QuickJS source tree under `bench/quickjs`.
The timed comparison also needs its built `libquickjs.a`. Keep assertions
enabled in the test programs. The host test runs the original 4,000-row
VDOM and 3,000-item JSON fixtures in separate VMs with an 8 MiB allocator
limit each. It verifies the logged results, peak usage and final teardown.

```bash
for test in c_host_test stdlib_test; do
    clang -O2 -fwrapv -Iinclude -Isrc -Ibench/quickjs \
        "tests/$test.c" src/xjs_stdlib{,_extra}.c build/libxjs.a \
        bench/quickjs/{libregexp,libunicode,cutils,dtoa}.c \
        -lpthread -lm -o "build/$test" && "build/$test"
done
clang -O3 -fwrapv -Iinclude -Ibench/quickjs bench/hot_paths.c \
    build/libxjs.a bench/quickjs/libquickjs.a -lpthread -lm -o build/hot_paths
build/hot_paths
```

`hot_paths` reports median call times and XJS allocator statistics. Peak bytes
and collection counts include fixture setup, two warmups and five timed calls
in a fresh VM per case. Compiler scratch buffers and JIT pages are outside the
allocator count. The [ARM64 performance review](docs/arm64-hot-paths.md)
covers whole scripts, closure calls, object allocation, deep property reads
and [the 8 MiB host tests](docs/arm64-hot-paths.md#large-graphs-under-an-8-mib-budget).
