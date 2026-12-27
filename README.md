<!--
    XJS Engine
    README.md    2026-12-28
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

XJS is an embeddable JavaScript engine written in **CX** for Aster and the Spica browser.
Run JavaScript source with the interpreter or ARM64 JIT, ship precompiled `.xjb` files
with a **98.8 KiB runtime on macOS ARM64**, or embed the engine through its [C11 API](include/xjs.h).

[JavaScript support](#javascript-support) · [Binary size](#binary-size) · [Performance](#performance) · [Memory budget](#memory-budget) · [Build and test](#building-and-verifying)

## JavaScript support

XJS targets a **modern ECMAScript subset**. Its [optional standard library](include/xjs_stdlib.h)
targets ES2022 and selected newer APIs. The table describes tested features in
[`f997238`](https://github.com/shezw/xjs/commit/f9972384cb464e6e2828df1b32eceac263672e8f).
Full ECMAScript conformance has yet to be measured with Test262.

| Area | Examples | Where to check |
|---|---|---|
| Language | `let`/`const`, closures, arrow functions, classes, prototypes, exceptions | [Closures](bench/cases/09_closures_hof.js), [classes](bench/cases/10_class_dom_tree.js), [exceptions](bench/cases/11_try_catch_error.js) |
| Modern syntax | Templates, destructuring, spread, rest and default parameters, `?.`, `??`, `for…of` | [Syntax and collections](bench/cases/15_modern_es_collections.js) |
| Data | Arrays, strings, `Map`, `Set`, typed arrays, JSON | [Array methods](bench/cases/13_array_str_hof.js), [typed arrays](bench/cases/12_typed_array_dsp.js), [JSON](bench/cases/07_aster_json.js) |
| Async and modules | Promises, `async`/`await`, microtasks, static ES module imports and exports | [Task ordering](bench/cases/14_async_promise.js), [ES modules](tests/esm/app.mjs) |
| C host with `xjs_install_stdlib(vm)` | Property descriptors, `Proxy`, `Reflect`, `Symbol`, `RegExp`, `Date`, `DataView`, `Promise.withResolvers` | [Standard library tests](tests/stdlib_test.c) |

The CLI has a smaller set of built-ins than a host with the optional library.
Hosts supply platform APIs such as the DOM and timers, and drive microtasks with
`xjs_drain_microtasks`. Aster and Spica use a [QuickJS C API adapter](bridge/qjs_compat/).

**Known compatibility gaps**

- [`JSON.stringify`](src/json.cx) visits at most 64 own keys per plain object. A
  70-field literal (`k0` through `k69`) lost the first six fields in both the CLI and the C host.
- The [compiler](src/compiler.cx) accepts `with` after `"use strict"`.

## Binary size

Measured on **Apple M4 · macOS 27.2.1 · Apple Clang 21.0.0 · ARM64**. File sizes
include Mach-O headers and data. `__text` counts native instructions. One KiB is 1,024 bytes.

| Artifact | Contents | Build | File | `__text` |
|---|---|---|---:|---:|
| `xjs-rt` | `.xjb` interpreter, no parser or JIT | `-Oz` | **98.8 KiB** | 67.0 KiB |
| `xjs_sz` | Source compiler, VM and ARM64 JIT | `-Oz` | **213.1 KiB** | 162.5 KiB |
| `xjs` | Same CLI, used for timings below | `-O3` | 433.9 KiB | 323.0 KiB |
| Minimal C host | Create VM, evaluate source, drain tasks, destroy VM | `-Oz` | 200.6 KiB | 149.2 KiB |
| C host with standard library | Same host plus built-ins and RegExp dependencies | `-Oz` | **355.5 KiB** | 235.7 KiB |
| `libxjs.a` | C API and engine, before linking the host or optional library | `-O3` | 636.6 KiB | 365.1 KiB |

The `-Oz` builds use `-Wl,-dead_strip -Wl,-x`. The archive row reports the file size
of `libxjs.a` and the code in its single object. For deployment, measure the linked
executable and add your scripts or bytecode. [Reproduce the C host sizes](docs/arm64-hot-paths.md#linked-c-host-size).
ARM32 builds still need on-device measurements.

## Performance

On the same M4, the **4,000-row VDOM diff** took 15.30 ms with the JIT and
15.46 ms with the interpreter. The **10-million-iteration integer loop** went
from 71.62 ms to 18.92 ms with the JIT. The collections test was close to
parity with QuickJS.

[15 scripts](bench/cases/) · QuickJS 2026-06-04 · Node.js 26.3.0 (V8 14.6).
All 15 printed results agreed across XJS with and without JIT, QuickJS, and Node
with and without JIT. Each time is the **best of three fresh runs in milliseconds**.
The last column divides QuickJS time by XJS JIT time before rounding. Above 1× favors XJS.

| Workload | XJS interpreter | XJS ARM64 JIT | QuickJS | V8 JIT | QJS / XJS |
|---|---:|---:|---:|---:|---:|
| [Integer loop](bench/cases/01_tight_loop.js) | 71.62 | 18.92 | 86.90 | 8.91 | 4.59× |
| [Recursive Fibonacci (32)](bench/cases/02_fib32.js) | 121.00 | 16.12 | 94.65 | 19.95 | 5.87× |
| [Object property updates](bench/cases/03_obj_ic_prop.js) | 48.42 | 11.59 | 31.64 | 8.60 | 2.73× |
| [Sieve (200,000)](bench/cases/04_sieve200k.js) | 8.15 | 2.97 | 9.46 | 8.34 | 3.18× |
| [Floating-point physics](bench/cases/05_physics_f64.js) | 223.79 | 60.29 | 154.17 | 21.14 | 2.56× |
| [VDOM build and diff](bench/cases/06_aster_vdom.js) | 15.46 | 15.30 | 23.45 | 12.52 | 1.53× |
| [JSON round trips](bench/cases/07_aster_json.js) | 20.16 | 17.08 | 43.68 | 18.63 | 2.56× |
| [2D transforms](bench/cases/08_aster_numeric.js) | 18.38 | 4.96 | 13.34 | 6.55 | 2.69× |
| [Closures and callbacks](bench/cases/09_closures_hof.js) | 11.36 | 7.29 | 8.92 | 7.49 | 1.22× |
| [Class-based DOM tree](bench/cases/10_class_dom_tree.js) | 10.11 | 9.21 | 10.89 | 5.89 | 1.18× |
| [Exceptions](bench/cases/11_try_catch_error.js) | 3.18 | 3.31 | 13.83 | 37.80 | 4.18× |
| [Typed array DSP](bench/cases/12_typed_array_dsp.js) | 6.69 | 1.51 | 6.94 | 7.99 | 4.60× |
| [Array and string methods](bench/cases/13_array_str_hof.js) | 1.45 | 1.06 | 2.06 | 5.43 | 1.94× |
| [Async and Promises](bench/cases/14_async_promise.js) | 0.49 | 0.48 | 2.93 | 6.63 | 6.05× |
| [Modern syntax, Map and Set](bench/cases/15_modern_es_collections.js) | 0.77 | 0.84 | 0.81 | 5.10 | 0.96× |

[`bench/compare.sh`](bench/compare.sh) times the script body inside each engine.
XJS includes JIT compilation and the microtask drain. The timers exclude process
startup and initial source parsing. Async completion and console output depend
on the host, so treat sub-millisecond differences with caution. These results
compare whole engines on this machine. They do not isolate CX versus C.

[More measurements](docs/arm64-hot-paths.md) cover warm calls from C, allocation,
deep property access and GC pauses.

<details>
<summary>Earlier Aster and Spica integration results on macOS ARM64</summary>

These historical host measurements used different scripts and iteration counts.
They have not been rerun on `f997238`.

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

In a separate headless Cairo run, Aster reported 16/16 sites passing with no
observed crashes or leaks. Total CPU time was 14.34 s for XJS and 20.28 s
for QuickJS. Average peak heap was about 22% lower with XJS. The linked
Spica binaries measured 7.8 MB with XJS and 8.6 MB with QuickJS.

</details>

## Memory budget

`XjsConfig.memory_limit` caps allocations tracked by [`XjsMem`](src/mem.cx).
Budget separately for the C stack, compiler and module storage outside the
allocator, JIT pages and any temporary storage used by `realloc`.

| [C host test](tests/c_host_test.c) with an 8 MiB limit | Peak tracked heap | Result |
|---|---:|---|
| 4,000 VDOM rows, five diffs in a fresh VM | 6.42 MiB | Pass |
| 3,000 JSON items, five round trips in a fresh VM | 6.97 MiB | Pass |

**Order matters in a reused VM.** With an explicit collection between scripts,
JSON → VDOM passed at 6.99 MiB. VDOM → JSON returned `XJS_ERR_OOM` at the
8 MiB limit because the VM retained object pool capacity. See the
[shared VM measurements](docs/arm64-hot-paths.md#reusing-one-vm).

## Building and verifying

Run these Bash commands from `projects/xjs` in the CX checkout with `cxc2`
and the CX runtime headers available. The linker flags below target macOS.

```bash
mkdir -p build
CXC=${CXC:-../../cxc/build/cxc2}
flags=(-fwrapv -DNDEBUG -Wno-parentheses-equality -Iinclude -Isrc -I../../cxc0/runtime)
small=(-Oz -Wl,-dead_strip -Wl,-x)
"$CXC" emit-c src/main.cx --root src -o build/xjs.c
"$CXC" emit-c src/runtime_main.cx --root src -o build/xjs-rt.c
"$CXC" emit-c src/capi.cx --shared --root src -o build/libxjs.c
clang -O3 "${flags[@]}" build/xjs.c -o build/xjs -lpthread -lm
clang "${flags[@]}" "${small[@]}" build/xjs.c -o build/xjs_sz -lpthread -lm
clang "${flags[@]}" "${small[@]}" build/xjs-rt.c -o build/xjs-rt -lm
clang -O3 "${flags[@]}" -c build/libxjs.c -o build/libxjs.o
ar rcs build/libxjs.a build/libxjs.o

wc -c build/{xjs-rt,xjs_sz,xjs,libxjs.a}
size -m build/{xjs-rt,xjs_sz,xjs,libxjs.o} | grep __text
build/xjs selftest
build/xjs run tests/esm/app.mjs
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

### Cross-engine and C host tests

Place a local QuickJS 2026-06-04 source tree under `bench/quickjs`. The comparison
needs Python 3 and Node.js on `PATH`. The separate interpreter loop uses the
same `bench-file` timer. Take the lowest `XJS_EXEC_MS` per script.

```bash
make -C bench/quickjs qjs libquickjs.a
bash bench/compare.sh
for script in bench/cases/*.js; do
    echo "$script"
    for run in 1 2 3; do build/xjs --no-jit bench-file "$script"; done
done
```

Keep assertions enabled for the host tests. The optional C library uses
QuickJS's RegExp, Unicode and number conversion sources. The Aster integration
in [`stdlib_test.c`](tests/stdlib_test.c) uses two hardcoded paths to
`src/script/abort.js` and `src/script/matrix.js`. Adjust those paths for your
Aster checkout or run just `c_host_test` in the loop below.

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

## Internals

The [register VM](src/vm.cx) uses [64-bit NaN-boxed values](src/value.cx),
[32-bit instructions](src/bytecode.cx) and two-shape property caches.
The [ARM64](src/jit_arm64.cx) and [ARM32](src/jit_arm32.cx) backends generate
native code in CX. Each isolate has a [mark-and-sweep heap](src/heap.cx).
[Workers](src/worker.cx) can share read-only modules and transfer buffers.

## Repository layout

```text
xjs/
├── cx.toml                   # CX package manifest (xjs & xjs-rt targets)
├── include/                  # C11 embedding headers (xjs.h, xjs_stdlib.h, xjs_jit_mem.h)
├── src/                      # Pure-CX engine core (compiler, VM, GC, JSON, modules, ARM64/ARM32 JIT) + C stdlib
├── bridge/qjs_compat/        # QuickJS C API compatibility shim for Aster / Spica
├── tests/                    # C host ABI tests, stdlib tests, and ESM fixture modules
├── bench/                    # Cross-engine benchmark cases & comparison runner
└── docs/xjs-spec.md          # Architecture spec & phased roadmap
```
