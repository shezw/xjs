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
with a **196.4 KiB runtime on macOS ARM64**, or embed the engine through its [C11 API](include/xjs.h).

[JavaScript support](#javascript-support) · [Test262](docs/test262.md) · [Binary size](#binary-size) · [Performance](#performance) · [Memory budget](#memory-budget) · [Build and test](#building-and-verifying)

## JavaScript support

XJS targets a **modern ECMAScript subset**. Its [optional standard library](include/xjs_stdlib.h)
targets ES2022 and selected newer APIs. The examples link to tests for each execution environment.
The [Test262 results and runner](docs/test262.md#current-results) cover a pinned TC39 snapshot.
The C host passes **84,700 / 96,234 executed variants (88.01%)** with the
ARM64 JIT and with the interpreter. Both modes pass all 116 smoke variants.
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
waits and shared access across isolates are unsupported. Aster and Spica
use a [QuickJS C API adapter](bridge/qjs_compat/).

JavaScript string offsets use UTF-16 code units. String iteration groups a
surrogate pair into one code point. The C API still counts bytes in
`xjs_string` and `xjs_as_cstr`. It uses UTF-8 for scalar values and WTF-8 for
lone surrogates. [JSON](src/json.cx) and `Object.keys` share key enumeration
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

The [CLI module loader](src/module_loader.cx) supports up to 64 local files
including the entry. Use `.mjs` for modules, especially entries with only a
top-level `await`. Static imports read live bindings. `xjs run` resolves
computed `import()` paths on demand. The compiler bundles static imports
and literal dynamic paths, including JSON and text imports with a `type`
attribute. Both bytecode readers can run without the source tree. A computed
import can use an included module, but rejects a path outside the bundle.
`import.meta` embeds the source file's absolute URL.

An uncaught module rejection exits with status 2. A pending top-level
`await` with an empty job queue exits with status 13. The C API's `xjs_eval`
evaluates scripts. The [Test262 host](tests/test262_module.cx) links the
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

Measured on **Apple M4 · macOS 27.2.1 · ARM64**. XJS was built at
`5391aa4` with Apple Clang 21.0.0. Sizes use 1,024 bytes per KiB and
1,024 KiB per MiB. The `__text` column is the native code section within
the Mach-O files.

### Engine comparison

| Engine | Version | Files counted | Mach-O | `__text` | With bundled data |
|---|---|---|---:|---:|---:|
| XJS | `5391aa4` | `xjs` CLI with RegExp, `-O3` | 883.4 KiB | 689.1 KiB | 883.4 KiB |
| QuickJS | 2026-06-04 | `qjs` CLI | 2.37 MiB | 1.17 MiB | 2.37 MiB |
| V8 | 14.6.202 | `d8` shell with V8 linked in | 43.84 MiB | 24.04 MiB | 54.49 MiB |
| JavaScriptCore | WebKit `331689@main` | `jsc` + JavaScriptCore framework binary | 51.78 MiB | 25.56 MiB | 51.78 MiB |

The V8 bundle adds 10.65 MiB for ICU data and the startup snapshot.
The JSC row counts the ARM64 slice of the shell (730.1 KiB) and
its matching framework (51.07 MiB). All rows exclude system libraries
and generated JIT code. Build options and feature sets differ. The timing
table uses Node.js as the V8 host. [Builds, downloads and measurement
commands](docs/arm64-hot-paths.md#engine-binary-comparison) are available
for all four engines.

### XJS builds and embedded hosts

| Artifact | Contents | Build | File | `__text` |
|---|---|---|---:|---:|
| `xjs-rt` | Bytecode interpreter, no parser or JIT | `-Oz` | 196.4 KiB | 155.3 KiB |
| `xjs_sz` | Source compiler, VM and ARM64 JIT | `-Oz` | 359.6 KiB | 296.0 KiB |
| `xjs` | Compact CLI | `-O3` | 760.3 KiB | 624.5 KiB |
| `xjs-rt` + RegExp | Bytecode interpreter with libregexp | `-Oz` | 279.5 KiB | 190.0 KiB |
| `xjs_sz` + RegExp | CLI with libregexp | `-Oz` | 426.4 KiB | 326.0 KiB |
| `xjs` + RegExp | CLI used for the timings below | `-O3` | 883.4 KiB | 689.1 KiB |
| XJS C host | Create VM, evaluate source, drain tasks, destroy VM | `-Oz` | 386.8 KiB | 285.3 KiB |
| XJS C host with standard library | Same host plus built-ins and RegExp dependencies | `-Oz` | 593.8 KiB | 408.5 KiB |
| QuickJS C host | Evaluate source and drain jobs, without optional Intl and Temporal | `-Oz` | 499.5 KiB | 354.9 KiB |
| `libxjs.a` | Engine and C API before linking host or optional library | `-O3` | 1.11 MiB | 701.8 KiB |

The `-Oz` builds use `-Wl,-dead_strip -Wl,-x`. Only the standalone `xjs-rt`
build sets `-DXJS_RUNTIME_ONLY` to omit JIT dispatch and host callbacks.
The archive row reports the file size of `libxjs.a` and the code in its single
object. For deployment, measure the linked executable and add your scripts
or bytecode. [Reproduce the C host sizes](docs/arm64-hot-paths.md#linked-c-host-size).
ARM32 builds still need on-device measurements.

## Performance

For a comparison of three XJS revisions on the same Apple M4, see
[performance since the first Test262 run](docs/arm64-hot-paths.md#cost-of-the-test262-changes).

[15 scripts](bench/cases/) · XJS `5391aa4` · QuickJS 2026-06-04 · Node.js 26.3.0 (V8 14.6.202.34-node.20).
All 15 outputs matched across both XJS modes, QuickJS and both Node modes.
Times are the **best of three fresh runs in milliseconds**. The last two
columns divide QuickJS and V8 JIT times by XJS ARM64 JIT time before rounding.
In both columns, **above 1× favors XJS**. A 2× ratio means XJS took half the time.

| Workload | XJS interpreter | XJS ARM64 JIT | QuickJS | V8 JIT | QJS/XJS (JIT) | V8/XJS (JIT) |
|---|---:|---:|---:|---:|---:|---:|
| [Integer loop](bench/cases/01_tight_loop.js) | 68.86 | 16.58 | 81.90 | 10.19 | 4.94× | 0.61× |
| [Recursive Fibonacci (32)](bench/cases/02_fib32.js) | 145.47 | 17.29 | 100.35 | 17.58 | 5.80× | 1.02× |
| [Object property updates](bench/cases/03_obj_ic_prop.js) | 48.34 | 10.36 | 32.38 | 7.54 | 3.12× | 0.73× |
| [Sieve (200,000)](bench/cases/04_sieve200k.js) | 9.40 | 3.62 | 9.95 | 7.95 | 2.74× | 2.19× |
| [Floating-point physics](bench/cases/05_physics_f64.js) | 197.51 | 57.67 | 141.11 | 19.62 | 2.45× | 0.34× |
| [VDOM build and diff](bench/cases/06_aster_vdom.js) | 17.80 | 17.56 | 25.95 | 10.24 | 1.48× | 0.58× |
| [JSON round trips](bench/cases/07_aster_json.js) | 18.29 | 18.00 | 39.16 | 16.97 | 2.18× | 0.94× |
| [2D transforms](bench/cases/08_aster_numeric.js) | 14.95 | 4.45 | 12.84 | 4.76 | 2.88× | 1.07× |
| [Closures and callbacks](bench/cases/09_closures_hof.js) | 11.79 | 8.02 | 8.00 | 6.71 | 1.00× | 0.84× |
| [Class-based DOM tree](bench/cases/10_class_dom_tree.js) | 10.08 | 8.96 | 10.67 | 6.21 | 1.19× | 0.69× |
| [Exceptions](bench/cases/11_try_catch_error.js) | 4.68 | 4.49 | 15.85 | 33.70 | 3.53× | 7.51× |
| [Typed array DSP](bench/cases/12_typed_array_dsp.js) | 7.14 | 1.45 | 6.40 | 6.39 | 4.41× | 4.40× |
| [Array and string methods](bench/cases/13_array_str_hof.js) | 1.34 | 1.35 | 1.80 | 5.15 | 1.33× | 3.82× |
| [Async and Promises](bench/cases/14_async_promise.js) | 0.59 | 0.58 | 2.56 | 5.07 | 4.43× | 8.79× |
| [Modern syntax, Map and Set](bench/cases/15_modern_es_collections.js) | 0.93 | 0.84 | 0.74 | 4.76 | 0.88× | 5.70× |

[`bench/compare.sh`](bench/compare.sh) times the script body inside each engine.
XJS includes JIT compilation and the microtask drain. The timers exclude process
startup and initial source parsing. Async completion and console output depend
on the host, so treat sub-millisecond differences with caution. These results
compare whole engines on this machine. Set `XJS_BENCH_JSON=build/timings.json`
to save the timer readings and verified outputs.

[More measurements](docs/arm64-hot-paths.md) cover warm calls from C, allocation,
deep property access and GC pauses.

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

`XjsConfig.memory_limit` caps allocations tracked by [`XjsMem`](src/mem.cx).
Budget separately for the C stack, compiler and module storage outside the
allocator, JIT pages and any temporary storage used by `realloc`.

| [C host test](tests/c_host_test.c) with an 8 MiB limit | Peak tracked heap | Result |
|---|---:|---|
| 4,000 VDOM rows, five diffs in a fresh VM | 6.328 MiB | Pass |
| 3,000 JSON items, five round trips in a fresh VM | 6.993 MiB | Pass |
| JSON → VDOM → JSON → VDOM on one VM | 6.994 MiB | Pass |
| VDOM → JSON → VDOM → JSON on one VM | 6.994 MiB | Pass |

The reused VM calls `xjs_gc_collect(vm)` between scripts. When the VM is idle,
this can release unused tails of the object, array and string pools while
keeping live slot IDs stable. Both orders pass with JIT dispatch enabled and
disabled. See the [shared VM measurements](docs/arm64-hot-paths.md#reusing-one-vm)
for the effect of allocator behavior and retained objects. For repeated work,
pin the functions with `xjs_pin`, invoke them with `xjs_call`, and release them
with `xjs_unpin` when done. In 32 alternating calls the tracked peak stayed at
7,333,502 bytes after warmup.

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
clang "${flags[@]}" "${small[@]}" -DXJS_RUNTIME_ONLY build/xjs-rt.c -o build/xjs-rt -lm
clang -O3 "${flags[@]}" -c build/libxjs.c -o build/libxjs.o
ar rcs build/libxjs.a build/libxjs.o

wc -c build/{xjs-rt,xjs_sz,xjs,libxjs.a}
size -m build/{xjs-rt,xjs_sz,xjs,libxjs.o} | grep __text
build/xjs selftest
build/xjs run tests/esm/app.mjs
build/xjs compile tests/esm/app.mjs build/app.xjb
build/xjs run-bc build/app.xjb
build/xjs-rt build/app.xjb
build/xjs run tests/hot_paths.js
build/xjs --no-jit run tests/hot_paths.js
build/xjs compile tests/hot_paths.js build/hot.xjb
build/xjs-rt build/hot.xjb
```

Each run of the hot path test should print `hot paths passed`. The standalone
runtime executes bytecode without a JIT. On supported ARM64 targets the main
CLI uses the native backend by default. A host interrupt handler keeps
execution in the interpreter so that loop back edges can poll it.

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

### Cross-engine and C host tests

Place a local QuickJS 2026-06-04 source tree under `bench/quickjs`. The comparison
needs Python 3 and Node.js on `PATH`. The script checks the outputs of the
XJS JIT, the XJS interpreter, QuickJS and Node with and without JIT.

```bash
make -C bench/quickjs qjs libquickjs.a
bash bench/compare.sh
```

Keep assertions enabled for the host tests. The optional C library uses
QuickJS's RegExp, Unicode and number conversion sources. The Aster integration
in [`stdlib_test.c`](tests/stdlib_test.c) uses two hardcoded paths to
`src/script/abort.js` and `src/script/matrix.js`. Adjust those paths for your
Aster checkout or run just `c_host_test` in the loop below.

```bash
for test in c_host_test stdlib_test; do
    clang -std=c11 -D_GNU_SOURCE -D_DARWIN_C_SOURCE -O2 -fwrapv -Iinclude -Isrc -Ibench/quickjs \
        "tests/$test.c" src/xjs_stdlib{,_extra}.c build/libxjs.a \
        bench/quickjs/{libregexp,libunicode,cutils,dtoa}.c \
        -lpthread -lm -o "build/$test" && "build/$test"
done
build/c_host_test --stress
python3 -B tests/semantics.py --reference
python3 -B tests/modules.py --reference
clang -O3 -fwrapv -Iinclude -Ibench/quickjs bench/hot_paths.c \
    build/libxjs.a bench/quickjs/libquickjs.a -lpthread -lm -o build/hot_paths
build/hot_paths
```

[The regression runner](tests/semantics.py) checks the CLI, `--no-jit`,
`c_host_test --eval-file` with the standard library, and compilation followed by
`xjs-rt`. It checks selected XJB3 through XJBB headers. The [module
runner](tests/modules.py) also runs `xjs run-bc` and hides the original
files before running bytecode. Syntax errors must fail at compile time.
All three Python runners accept `--build DIR` for an isolated build. Omit `--reference`
to skip Node and QuickJS.

`hot_paths` reports median call times and XJS allocator statistics. Peak bytes
and collection counts include fixture setup, two warmups and five timed calls
in a fresh VM per case. Compiler scratch buffers and JIT pages are outside the
allocator count. The [ARM64 performance review](docs/arm64-hot-paths.md)
covers whole scripts, closure calls, object allocation, deep property reads
and [the 8 MiB host tests](docs/arm64-hot-paths.md#large-graphs-under-an-8-mib-budget).

### Test262

The official suite is an optional, pinned submodule. To run the default
[64-file smoke set](tests/test262-smoke.txt), use the CX toolchain and
QuickJS sources above, Python 3.9 or later and PyYAML.

```bash
git submodule update --init --depth 1 -- tests/test262
python3 -m pip install PyYAML
bash tests/build_test262.sh
python3 -B tests/test262_runner_test.py
python3 -B tests/run_test262.py
python3 -B tests/run_test262.py --no-jit
```

The test executable installs the standard library and links the module
loader. Ordinary builds have no Test262 dependency. See the [full results,
filters and regression comparison](docs/test262.md) for `--all`, `--feature`,
`--shard`, JSON reports and separate CLI and bytecode measurements.

### Enabling RegExp

Reuse the generated C files, Bash arrays and C host test from the previous
steps. Only the standalone executables need `-DXJS_WITH_REGEXP`. For the C
host, [the standard library](src/xjs_stdlib_extra.c) provides the driver.
Keep the engine archive independent of libregexp.

```bash
d=build/with-regexp
mkdir -p "$d"
re=(-DXJS_WITH_REGEXP -Ibench/quickjs bench/quickjs/{libregexp,libunicode,cutils,dtoa}.c)
clang -O3 "${flags[@]}" "${re[@]}" build/xjs.c -o "$d/xjs" -lpthread -lm
clang "${flags[@]}" "${small[@]}" "${re[@]}" build/xjs.c -o "$d/xjs_sz" -lpthread -lm
clang "${flags[@]}" "${small[@]}" -DXJS_RUNTIME_ONLY "${re[@]}" build/xjs-rt.c -o "$d/xjs-rt" -lm
cp build/c_host_test "$d/"
for suite in semantics regexp modules; do
    python3 -B "tests/$suite.py" --build "$d" --reference
done
XJS_BUILD_DIR="$d" bash bench/compare.sh
```

The comparison script runs the same XJS binary with JIT enabled and with
`--no-jit`. The regular expression program and working buffers count toward
the VM allocator limit. Literal validation during parsing uses compiler
scratch space outside that limit.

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
├── src/                      # CX engine core (compiler, VM, GC, JSON, modules, ARM64/ARM32 JIT) + C stdlib
├── bridge/qjs_compat/        # QuickJS C API compatibility shim for Aster / Spica
├── tests/                    # C host and stdlib tests, cross-engine scripts, module graphs and optional Test262
├── bench/                    # Cross-engine benchmark cases & comparison runner
└── docs/                     # Architecture, ARM64 measurements and Test262 results
```
