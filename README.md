<!--
    XJS Engine
    README.md    2026-12-30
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

XJS is an embeddable JavaScript engine for Aster and the Spica browser.
The compiler, bytecode loader, VM and embedding library are written in **C11**.
Run `make` to build the interpreter, the [C API](include/xjs.h) and the
parser-free `xjs-rt`. The core has no external language runtime or build-time
code generator. Optional ARM backends are disabled by default.

[JavaScript support](#javascript-support) · [Test262](docs/test262.md) · [Binary size](#binary-size) · [Performance](#performance) · [RK3506J and Aster](docs/rk3506-aster.md) · [Memory budget](#memory-budget) · [Build and test](#building-and-verifying)

## JavaScript support

XJS targets a **modern ECMAScript subset**. Its [optional standard library](include/xjs_stdlib.h)
targets ES2022 and selected newer APIs. The examples link to tests for each execution environment.
The [Test262 results and runner](docs/test262.md#current-results) cover a pinned TC39 snapshot.
The C11 interpreter with the standard library passes **84,822 / 96,234
executed variants (88.14%)** and all 116 smoke variants.
The full run spans multiple ECMAScript editions and proposals.

| Area | Examples | Where to check |
|---|---|---|
| Language | `let`/`const`, closures, arrow functions, classes, prototypes, exceptions | [Closures](bench/cases/09_closures_hof.js), [classes](bench/cases/10_class_dom_tree.js), [exceptions](bench/cases/11_try_catch_error.js) |
| Semantics | UTF-16 string indexing, `BigInt` arithmetic, sparse arrays, `const` writes, temporal dead zones, strict mode and lexical `with` | [Script regressions](tests/semantics.py) |
| Modern syntax | Templates, destructuring, spread, rest and default parameters, `?.`, `??`, `for…of` | [Syntax and collections](bench/cases/15_modern_es_collections.js) |
| Data | Arrays, strings, `Map`, `Set`, typed arrays, JSON | [Array methods](bench/cases/13_array_str_hof.js), [typed arrays](bench/cases/12_typed_array_dsp.js), [JSON](bench/cases/07_aster_json.js) |
| Async and modules | Promises, thenables, `async`/`await`, microtasks, live imports, re-exports and top-level `await` | [Task ordering](bench/cases/14_async_promise.js), [Module tests](tests/modules.py) |
| Errors and properties | `Error.cause`, `AggregateError`, `Object.defineProperty`, `Reflect.ownKeys`, `Symbol` | [Script regressions](tests/semantics.py) |
| Iteration and cleanup | Generators, `yield*` delegation, async generators, `for await…of`, iterator cleanup, `using` and `await using` | [Generator and iterator tests](tests/semantics.py) |
| Optional RegExp engine | Named groups, UTF-16 match indices with `d`, `matchAll`, `replaceAll`, `search` and `split` | [RegExp tests](tests/regexp.py) |
| C host with `xjs_install_stdlib(vm)` | RegExp, `Proxy`, `Reflect`, `Date`, `DataView`, resizable buffers, `Atomics`, `Promise.withResolvers` | [Standard library tests](tests/stdlib_test.c) |

The CLI has a smaller set of built-ins than a host with the optional library.
Hosts supply platform APIs such as the DOM and timers, and drive microtasks with
`xjs_drain_microtasks`. For finite `Atomics.waitAsync` timeouts, schedule
the next drain using `xjs_next_wait_ms(vm)`. A return value of −1 means no
finite deadline. Waiters and notifications are local to one VM. Blocking
waits and shared access across isolates are unsupported. Embedders integrate
directly through the standalone C11 [embedding API](include/xjs.h) and
optional [standard library](include/xjs_stdlib.h).

JavaScript string offsets use UTF-16 code units. String iteration groups a
surrogate pair into one code point. The C API still counts bytes in
`xjs_string` and `xjs_as_cstr`. It uses UTF-8 for scalar values and WTF-8 for
lone surrogates. [JSON](src/core/json.c) and `Object.keys` share key enumeration
with the C API. The [regressions](tests/semantics.py) check JSON round trips
with 513 named keys and enumeration with 10,000 indexed keys. The JSON
parser retains its nesting limit of 64.

Each evaluation of a class creates fresh private names. Private fields,
methods and accessors check the receiver and stay out of public key lists.
The compiler stores up to 128 class members, subject to register and closure
limits. A class containing only uninitialized private fields can declare more.
The compiler checks every name for duplicates and emits one initialization
check because no method or initializer can refer to individual fields.

Ordinary calls accept up to 255 arguments including bound and spread values.
Larger lists throw `RangeError`. The fast paths for `String.fromCharCode`
and `String.fromCodePoint` can consume longer lists via spread or `apply`.
The C entry points `xjs_call` and `xjs_construct` return `XJS_ERR_INVALID`
for counts outside `0..XJS_MAX_ARGS` or a nonzero count without an argument array.

The [CLI module loader](src/core/module_loader.c) supports up to 64 local files
including the entry. Use `.mjs` for modules, especially entries with only a
top-level `await`. Static imports read live bindings. `xjs run` resolves
computed `import()` paths on demand. The compiler bundles static imports
and literal dynamic paths, including JSON and text imports with a `type`
attribute. Both bytecode readers can run without the source tree. A computed
import can use an included module, but rejects a path outside the bundle.
`import.meta` embeds the source file's absolute URL.

An uncaught module rejection exits with status 2. A pending top-level
`await` with an empty job queue exits with status 13. The C API's `xjs_eval`
evaluates scripts. The [Test262 host](tests/test262_module.c) links the
loader separately.

The compact CLI and standalone runtime check RegExp flags and expose
pattern metadata. They cannot validate all pattern syntax. Executing a
match without a backend throws `TypeError: RegExp engine not linked`.
[Link the optional backend](#enabling-regexp) in each executable that
needs it. A C host gets the same engine from `xjs_install_stdlib(vm)`.

**Known gaps** include class and `super` semantics, direct `eval`, Annex B
block functions, deferred imports, `Temporal` and `ShadowRealm`. The
[module tests](tests/modules.py) cover cycles with hoisted functions and
temporal dead zones. See the [full Test262 breakdown](docs/test262.md#current-results)
for failures, memory limits and unavailable host operations.

## Binary size

Measured on **Apple M4 · macOS 27.2.1 · ARM64**. The [2026-12-30 C11 interpreter](docs/c11-interpreter.md)
uses Apple Clang 21.0.0 with both native backends compiled out. Sizes use 1,024 bytes per KiB and
1,024 KiB per MiB. The `__text` column is the native code section within
the Mach-O files.

### Engine comparison

| Engine | Version | Files counted | Mach-O | `__text` | With bundled data |
|---|---|---|---:|---:|---:|
| XJS | 0.1.0 (2026-12-30) | `xjs` CLI with RegExp, `-O3` | 878.9 KiB | 687.6 KiB | 878.9 KiB |
| QuickJS | 2026-06-04 | `qjs` CLI | 2.37 MiB | 1.17 MiB | 2.37 MiB |
| V8 | 14.6.202 | `d8` shell with V8 linked in | 43.84 MiB | 24.04 MiB | 54.49 MiB |
| JavaScriptCore | WebKit `331689@main` | `jsc` + JavaScriptCore framework binary | 51.78 MiB | 25.56 MiB | 51.78 MiB |

The V8 bundle adds 10.65 MiB for ICU data and the startup snapshot.
The JSC row counts the ARM64 slice of the shell (730.1 KiB) and
its matching framework (51.07 MiB). All rows exclude system libraries
and generated JIT code. Build options and feature sets differ. The historical performance
table used Node.js as the V8 host. [Builds, downloads and measurement
commands](docs/arm64-hot-paths.md#engine-binary-comparison) are available
for all four engines.

### XJS builds and embedded hosts

| Artifact | Contents | Build | File | `__text` |
|---|---|---|---:|---:|
| `xjs-rt` | Bytecode interpreter, no parser or JIT | `-Oz` | 212.6 KiB | 177.5 KiB |
| `xjs_sz` | Source compiler and interpreter | `-Oz` | 375.4 KiB | 307.8 KiB |
| `xjs` | Default CLI used below | `-O3` | 744.2 KiB | 632.0 KiB |
| `xjs-rt` + RegExp | Bytecode interpreter with libregexp | `-Oz` | 279.5 KiB | 192.3 KiB |
| `xjs_sz` + RegExp | CLI with libregexp | `-Oz` | 409.9 KiB | 301.5 KiB |
| `xjs` + RegExp | CLI with libregexp | `-O3` | 878.9 KiB | 687.6 KiB |
| XJS C host | Create VM, evaluate source, drain tasks, destroy VM | `-Oz` | 310.5 KiB | 254.8 KiB |
| XJS C host with standard library | Same host plus built-ins and standalone C11 RegExp | `-Oz` | 517.0 KiB | 378.7 KiB |
| QuickJS C host | Evaluate source and drain jobs, without optional Intl and Temporal | `-Oz` | 499.5 KiB | 354.9 KiB |
| `libxjs.a` | Engine and C API before linking host or optional library | `-O3` | 946.8 KiB | 658.6 KiB |

The `-Oz` builds use `-Wl,-dead_strip -Wl,-x`. The standalone `xjs-rt` entry
defines `XJS_RUNTIME_ONLY` to omit the parser and host callbacks.
The archive row reports the file size of `libxjs.a` and the code in its single
object. For deployment, measure the linked executable and add your scripts
or bytecode. [Reproduce the C host sizes](docs/arm64-hot-paths.md#linked-c-host-size).

On **ESP32-S3** (Xtensa LX7, ESP-IDF v5.5.5 `-O3`), the standalone `xjs_core`
firmware image is 704.8 KiB (`.flash.text` 526.1 KiB), and the full standalone
`xjs` firmware with standard library and built-in C11 RegExp is **911.4 KiB**
(`933,248 B`, `.flash.text` 683.4 KiB) — smaller than the standalone QuickJS 2026-06-04
firmware (`923.6 KiB` / `945,728 B`, `.flash.text` 683.4 KiB).

On ARMv7 Linux, GCC 8.3 built a stripped `xjs-rt` of 165,328 bytes at `-Os`.
The [RK3506J timing viewers](docs/c11-interpreter.md#dynamic-ui) include
Aster, Roman and identical timing hooks. Their stripped sizes were
6,697,260 bytes with XJS and 6,783,156 bytes with QuickJS.

## Performance

### C11 interpreters

Across **Apple M4**, **ESP32-S3 (240 MHz Xtensa LX7, 8 MiB Octal PSRAM)** and
**RK3506J (1.2 GHz Cortex-A7)**, standalone C11 XJS runs **without JIT**:

- **Apple M4**: XJS finishes **15 of 15** CLI workloads faster than QuickJS (**2.03×** geometric mean, `1.17×`–`5.20×`), **10 of 10** warm C embedding calls faster (**1.68×** geometric mean, `1.14×`–`2.66×`), and **14 of 14** native `xjs.h` host binding loops faster (**1.83×** geometric mean, `1.08×`–`4.20×`).
- **ESP32-S3 (240 MHz, 8 MiB PSRAM)**: XJS reaches **1.56×** geometric mean on `mcu15`, **1.61×** on `hot10` (10/10 wins), **1.70×** on `bind14` (14/14 wins), and **1.54×** across all 15 unscaled `desk15` workloads (0 OOMs, 0 cases below `0.98×`).
- **RK3506J**: XJS finished 13 of 15 scripts faster than QuickJS (**1.56×** geometric mean).

The table gives median script execution time in milliseconds (**without JIT**).
QJS/XJS divides QuickJS time by XJS time, so values above 1× favor XJS. All
printed results and checksums matched across engines.

| Workload | Apple M4 XJS | Apple M4 QJS | M4 QJS/XJS | ESP32-S3 XJS | ESP32-S3 QJS | S3 QJS/XJS |
|---|---:|---:|---:|---:|---:|---:|
| [Integer loop](bench/cases/01_tight_loop.js) | 27.77 | 77.45 | **2.79×** | 6879.58 | 16801.06 | **2.44×** |
| [Recursive Fibonacci (32)](bench/cases/02_fib32.js) | 77.71 | 90.75 | **1.17×** | 12034.75 | 14137.33 | **1.17×** |
| [Object property updates](bench/cases/03_obj_ic_prop.js) | 21.86 | 31.59 | **1.45×** | 6893.06 | 9527.36 | **1.38×** |
| [Sieve (200,000)](bench/cases/04_sieve200k.js) | 3.92 | 11.07 | **2.83×** | 1335.10 | 1918.07 | **1.44×** |
| [Floating-point physics](bench/cases/05_physics_f64.js) | 105.08 | 134.98 | **1.28×** | 33321.06 | 45615.80 | **1.37×** |
| [VDOM build and diff](bench/cases/06_aster_vdom.js) | 11.83 | 22.29 | **1.88×** | 4327.48 | 5284.72 | **1.22×** |
| [JSON round trips](bench/cases/07_aster_json.js) | 14.01 | 34.90 | **2.49×** | 5079.98 | 5916.74 | **1.16×** |
| [2D transforms](bench/cases/08_aster_numeric.js) | 6.18 | 11.39 | **1.84×** | 2272.84 | 3733.49 | **1.64×** |
| [Closures and callbacks](bench/cases/09_closures_hof.js) | 6.23 | 7.70 | **1.24×** | 1263.38 | 1239.55 | **0.98×** |
| [Class-based DOM tree](bench/cases/10_class_dom_tree.js) | 6.43 | 9.81 | **1.53×** | 1474.69 | 1727.53 | **1.17×** |
| [Exceptions](bench/cases/11_try_catch_error.js) | 2.44 | 11.76 | **4.82×** | 678.77 | 1938.29 | **2.86×** |
| [Typed array DSP](bench/cases/12_typed_array_dsp.js) | 2.90 | 5.71 | **1.97×** | 829.71 | 1274.85 | **1.54×** |
| [Array and string methods](bench/cases/13_array_str_hof.js) | 0.91 | 1.74 | **1.90×** | 180.95 | 280.40 | **1.55×** |
| [Async and Promises](bench/cases/14_async_promise.js) | 0.47 | 2.43 | **5.20×** | 113.86 | 490.87 | **4.31×** |
| [Modern syntax, Map and Set](bench/cases/15_modern_es_collections.js) | 0.47 | 0.69 | **1.47×** | 106.84 | 112.40 | **1.05×** |
| **Geometric mean** | | | **2.03×** | | | **1.54×** |

See the [migration comparison, profiling and reproduction steps](docs/c11-interpreter.md)
for the previous interpreter, warm C host calls and dynamic pages.

<details>
<summary>Historical ARM JIT results before the C11 migration</summary>

The following measurements used earlier builds and a different timing
method. The default C11 build runs the interpreter.

On [RK3506J](docs/rk3506-aster.md#dynamic-ui-on-armv7), the ARM32 JIT
with the watchdog enabled took **5.63 ms per animation callback** on the
24-card page, down from 7.14 ms. QuickJS took 4.71 ms. These medians
include synchronous DOM writes. In the 5 s runs, XJS reached 15.46 FPS
on the cards page, 15.95 on Kiosk React and 16.50 on Kiosk Vue.
QuickJS reached 15.66, 16.60 and 17.20 FPS respectively.
The [earlier startup tests](docs/rk3506-aster.md#startup-and-first-frames)
measured median JS+DOM times of 127.86 ms for an empty page and 158.87 ms
for `svg-icons` over nine runs.

For Apple M4, see the [25-round comparison](docs/arm64-hot-paths.md#counted-loops-and-nested-calls)
and the [earlier Test262 comparison](docs/arm64-hot-paths.md#cost-of-the-test262-changes).

[15 scripts](bench/cases/) · XJS 0.1.0 (2026-12-30) · QuickJS 2026-06-04 · Node.js 26.3.0 (V8 14.6.202.34-node.20).
All 15 outputs matched across both XJS modes, QuickJS and both Node modes.
Times are the **best of three fresh runs in milliseconds**. The last two
columns divide QuickJS and V8 JIT times by XJS ARM64 JIT time before rounding.
In both columns, **above 1× favors XJS**. A 2× ratio means XJS took half the time.

| Workload | XJS interpreter | XJS ARM64 JIT | QuickJS | V8 JIT | QJS/XJS (JIT) | V8/XJS (JIT) |
|---|---:|---:|---:|---:|---:|---:|
| [Integer loop](bench/cases/01_tight_loop.js) | 67.78 | 4.52 | 78.60 | 8.73 | 17.39× | 1.93× |
| [Recursive Fibonacci (32)](bench/cases/02_fib32.js) | 141.06 | 16.97 | 95.66 | 16.74 | 5.64× | 0.99× |
| [Object property updates](bench/cases/03_obj_ic_prop.js) | 39.86 | 1.30 | 31.81 | 6.67 | 24.43× | 5.13× |
| [Sieve (200,000)](bench/cases/04_sieve200k.js) | 9.75 | 3.32 | 9.17 | 7.56 | 2.76× | 2.27× |
| [Floating-point physics](bench/cases/05_physics_f64.js) | 165.96 | 11.56 | 139.30 | 18.51 | 12.05× | 1.60× |
| [VDOM build and diff](bench/cases/06_aster_vdom.js) | 16.50 | 7.69 | 22.35 | 9.24 | 2.91× | 1.20× |
| [JSON round trips](bench/cases/07_aster_json.js) | 14.89 | 14.46 | 35.78 | 14.96 | 2.47× | 1.04× |
| [2D transforms](bench/cases/08_aster_numeric.js) | 13.87 | 0.39 | 11.22 | 4.63 | 28.70× | 11.85× |
| [Closures and callbacks](bench/cases/09_closures_hof.js) | 11.43 | 2.23 | 7.92 | 5.62 | 3.56× | 2.53× |
| [Class-based DOM tree](bench/cases/10_class_dom_tree.js) | 10.10 | 2.23 | 10.20 | 5.50 | 4.58× | 2.47× |
| [Exceptions](bench/cases/11_try_catch_error.js) | 3.89 | 3.71 | 13.03 | 29.99 | 3.51× | 8.09× |
| [Typed array DSP](bench/cases/12_typed_array_dsp.js) | 6.30 | 1.48 | 6.49 | 6.18 | 4.40× | 4.19× |
| [Array and string methods](bench/cases/13_array_str_hof.js) | 1.33 | 1.35 | 1.80 | 4.58 | 1.33× | 3.38× |
| [Async and Promises](bench/cases/14_async_promise.js) | 0.62 | 0.61 | 2.55 | 5.07 | 4.17× | 8.30× |
| [Modern syntax, Map and Set](bench/cases/15_modern_es_collections.js) | 0.63 | 0.74 | 0.70 | 4.32 | 0.94× | 5.81× |

[`bench/compare.sh`](bench/compare.sh) times the script body inside each engine.
XJS includes JIT compilation and the microtask drain. The timers exclude process
startup and initial source parsing. Async completion and console output depend
on the host, so treat sub-millisecond differences with caution. These results
compare whole engines on this machine. Set `XJS_BENCH_JSON=build/timings.json`
to save the timer readings and verified outputs.

[More measurements](docs/arm64-hot-paths.md) cover warm calls from C, allocation,
deep property access and GC pauses.

</details>

<details>
<summary>Earlier Aster and Spica integration results on macOS ARM64</summary>

These historical host measurements used different scripts and iteration counts.
They predate the current build.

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

`XjsConfig.memory_limit` caps allocations tracked by [`XjsMem`](src/core/mem.c).
Budget separately for the C stack, compiler and module storage outside the
allocator, JIT pages and any temporary storage used by `realloc`.

| [C host test](tests/c_host_test.c) with an 8 MiB limit | Peak tracked heap | Result |
|---|---:|---|
| 4,000 VDOM rows, five diffs in a fresh VM | 6.380 MiB | Pass |
| 3,000 JSON items, five round trips in a fresh VM | 7.042 MiB | Pass |
| JSON → VDOM → JSON → VDOM on one VM | 7.042 MiB | Pass |
| VDOM → JSON → VDOM → JSON on one VM | 7.037 MiB | Pass |

The reused VM calls `xjs_gc_collect(vm)` between scripts. Collection can
release unused pool tails without moving live slot IDs. In the 32-run
alternating stress test, the largest tracked allocation total was
7,389,083 bytes. Hosts can pin a reusable function with `xjs_pin`, call it
through `xjs_call` and release it with `xjs_unpin`.

## Building and verifying

Run from the repository root. The default targets use a C11 compiler, an
archiver, make, the C math library and POSIX threads for the CLI worker tests.
`make test` uses only this checkout. Extra test dependencies are listed below.

```sh
make -j4
make test small
build/xjs --build-info
build/xjs run tests/esm/app.mjs
build/xjs compile tests/esm/app.mjs build/app.xjb
build/xjs run-bc build/app.xjb
build/xjs-rt build/app.xjb
```

`make` builds `build/xjs`, `build/xjs-rt` and `build/libxjs.a`.
`make small` adds `build/xjs_sz`. Set `BUILD_DIR` for a separate output
directory. The CLI reports `jit=none` in the default build. An opt-in build
on supported ARM targets uses `make BUILD_DIR=build/native XJS_NO_JIT=0`.
The standalone reader always uses the interpreter.

For an embedder, compile [src/xjs.c](src/xjs.c) once and include
[include/xjs.h](include/xjs.h) from the host. The entry includes the private
modules listed in [engine.inc](src/core/engine.inc). Compiling those modules
again would duplicate definitions. The equivalent direct build is

```sh
mkdir -p build
cc -std=c11 -O3 -fwrapv -DNDEBUG -DXJS_NO_JIT=1 -Iinclude -Isrc -c src/xjs.c -o build/libxjs.o
ar rcs build/libxjs.a build/libxjs.o
```

Use `-fwrapv` for signed interpreter arithmetic. Keep IEEE floating-point
semantics for NaN-boxed values and signed zero. Link `-lm` after the archive.
For ARMv7 cross builds see the [separate host and target instructions](docs/rk3506-aster.md#build-and-reproduce).

`run-bc` and `xjs-rt` also print the final script value when it differs
from `undefined`. End a script with `void 0;` to keep only explicit log output
when comparing it with `xjs run`. This matters for scripts ending in
a Promise expression.

Both bytecode readers accept XJB3 through XJBB. The compiler uses the
earliest compatible header. XJB4 adds integer-literal addition. XJB5 adds
checked bindings, strict functions, BigInt literals, array elisions and the
separate subtraction opcode. XJB6 covers runtime private names, class field
initialization, lexical captures of call context, forwarding `super` calls
and module completion. XJB7 adds generator suspension, iterator closing and
`finally` control flow. XJB8 adds iterator-based destructuring, object rest,
computed property key conversion and explicit resource management. XJB9
adds lexical `with` environments and strict direct `eval` selection. XJBA
caches tagged template objects and supports wide constant indexes. XJBB
distinguishes global identifier deletion from ordinary property deletion.
**Upgrade readers before deploying new bundles.**
Older readers reject newer headers. Recompile existing sources to pick up
compiler fixes such as private identity, constructor forwarding and generator resumption.

### Embedded bytecode

`xjs_compile_bytecode` emits a standalone little-endian script. Use
`xjs_load_bytecode` to append and execute it in an existing VM, then release
the input with `xjs_free_bytecode`. The loader copies by default. For trusted,
immutable storage aligned to eight bytes, `xjs_load_bytecode_ex` accepts
`XJS_BYTECODE_ROM_DATA`. Keep borrowed bytes alive until VM destruction.
The [Aster integration guide](docs/rk3506-aster.md) covers deferred execution,
separate host and target libraries and the migration from `XJSB`.

### Cross-engine and C host tests

Place QuickJS 2026-06-04 sources in `bench/quickjs` or set `QJS_DIR` for
cross-engine benchmarks and optional Unicode property RegExp tests. The
standalone interpreter, core archive and default `xjs_install_stdlib(vm)`
build with zero QuickJS files using XJS's built-in C11 RegExp engine.

```sh
make -j4 check
ASTER_ROOT=/path/to/Aster build/stdlib_test
make hot-paths bindings
make -C bench/quickjs qjs libquickjs.a
XJS_BENCH_JSON=build/timings.json make bench
```

`check` keeps assertions enabled in the native `xjs.h` host and standard library
test harnesses. Setting `ASTER_ROOT` also checks the actual `src/script/abort.js`
and `matrix.js` in that checkout. An unset path skips only that integration test.
For reference checks install Node.js, build `bench/quickjs/qjs` and pass
`SUITE_FLAGS=--reference` to `make check`.

[The C benchmark](bench/hot_paths.c) uses the two native embedding APIs
(`xjs.h` and `quickjs.h`), checks each return value, and reports the median
of five warmed interpreter calls. Both engines use the same C compiler and
optimization flags.

`make bindings` builds the standalone native [`xjs.h` host](bench/host_bindings_xjs.c)
against `libxjs.a` and the [`quickjs.h` host](bench/host_bindings.c) against QuickJS.
The [driver](bench/bindings.sh) verifies the return value, native state, call
count and string checksum before printing medians.

External-engine and chip-specific benchmarks are **disabled by default** and
require explicit configuration variables when enabled:

- `make bench-aster ENABLE_ASTER_BENCH=1 ASTER_SRC=... ASTER_LIB_DIR=... ASTER_FONT_PATH=... [ICU_PREFIX=...]`
- `make bench-ext-apps ENABLE_EXT_APPS_BENCH=1 XJS_EXT_APPS_DIR=...`
- `make bench-esp32s3 ENABLE_ESP32S3_BENCH=1 IDF_PATH=...`
- `make bench-rk3506 ENABLE_RK3506_BENCH=1 RK3506_FIXTURE_DIR=... RK3506_BIN_DIR=...`

[The CLI benchmark](bench/compare.sh) defaults to seven runs per case and reports
medians. The default C11 build measures the XJS interpreter and QuickJS.
Set `XJS_BENCH_BASELINE` to an earlier XJS CLI to compare both interpreters
in the same rotation. Set `XJS_BENCH_NODE=1` to include both Node modes.
`XJS_BENCH_RUNS=3 XJS_BENCH_STAT=best` selects the historical timing method.
Every run must return the same output. The optional JSON file includes
individual timings and the statistic used. On a board without Python, run
the [shell benchmark](bench/interpreters.sh) with two target executables.

```sh
XJS_BENCH_RUNS=7 sh bench/interpreters.sh ./xjs ./qjs bench/cases
```

Set `XJS_BENCH_SAMPLES=1` to log individual samples on standard error.

[The regression runner](tests/semantics.py) checks the CLI, `--no-jit`,
`c_host_test --eval-file` with the standard library, and compilation followed by
`xjs-rt`. It checks selected XJB3 through XJBB headers. The [module
runner](tests/modules.py) also runs `xjs run-bc` and hides the original
files before running bytecode. Syntax errors must fail at compile time.
All three Python runners accept `--build DIR` for an isolated build. Omit `--reference`
to skip Node and QuickJS.

### Test262

For the [64-file smoke set](tests/test262-smoke.txt) use Python 3.9 or
later, PyYAML and the same QuickJS support sources.

```sh
git submodule update --init --depth 1 -- tests/test262
python3 -m pip install PyYAML
make test262
python3 -B tests/run_test262.py --all --no-jit --report build/all.json
```

The test host links the module loader separately. The full suite has known
failures and returns a nonzero status. See [results and per-case regression
comparison](docs/test262.md) for the baseline, filters and skip reasons.

### Enabling RegExp

```sh
make -j4 BUILD_DIR=build/with-regexp WITH_REGEXP=1 small check
```

This adds the RegExp driver to the standalone executables. The C host
installs its driver through `xjs_install_stdlib`. The core archive remains
independent of libregexp. The program and working buffers count toward the
VM allocator limit. Literal validation uses separate compiler scratch space.

## Internals

The [register VM](src/core/vm.c) uses [64-bit NaN-boxed values](src/core/value.c),
[32-bit instructions](src/core/bytecode.c) and two-shape property caches.
The optional [ARM64](src/core/jit_arm64.c) and [ARM32](src/core/jit_arm32.c)
emitters are C modules selected at build time. Each isolate has a [mark-and-sweep heap](src/core/heap.c).
[Workers](src/core/worker.c) can share read-only modules and transfer buffers.

## Repository layout

```text
xjs/
├── Makefile                  # C11 build, tests, benchmarks and opt-in chip/engine targets
├── include/                  # Standalone C11 embedding headers (xjs.h, xjs_stdlib.h, xjs_jit_mem.h)
├── src/                      # C11 CLI, runtime and embedding entries, optional standard library
│   └── core/                 # Compiler, VM, heap, bytecode, module loader and optional ARM backends
├── tests/                    # C host and stdlib tests, cross-engine scripts, module graphs and optional Test262
├── bench/                    # Cross-engine benchmark cases, ESP32-S3 / RK3506 / Aster opt-in harnesses
└── docs/                     # Architecture, interpreter/ARM64 measurements and Test262 results
```
