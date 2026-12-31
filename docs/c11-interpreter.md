<!--
 XJS Engine
 docs/c11-interpreter.md    2026-12-30
  ______     __  __     ______     ______     __     __
 /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 @link    : https://github.com/shezw/xjs
 @author  : shezw
 @email   : hello@shezw.com
-->

# C11 interpreter on Apple M4, ESP32-S3 and RK3506J

Updated on 2026-12-31. The [15 CLI cases](../README.md#c11-interpreters),
warm C embedding calls, native `xjs.h` host bindings and [Aster pages](#dynamic-ui)
answer different questions. The scripts spend most of their time inside the
engine. Each UI repaint makes hundreds of synchronous native calls.

## What changed

The CLI, parser, compiler, VM, loader, optional ARM backends, C embedding
API and Test262 module host are now C11 source. The build needs no CX
compiler, CX runtime or source generation step. [engine.inc](../src/core/engine.inc)
selects the private implementation files for each entry. One translation
unit per entry allows inlining across the interpreter, value and heap
modules. Changes to private headers trigger a rebuild of the entry.

The [interpreter](../src/core/vm.c) shares call setup across direct calls
and methods and inlines the common native and accessor paths in optimized
builds. JavaScript and C callbacks may re-enter the VM, compile more code
or throw. The interpreter reloads the instruction stream on return, retains
the ROM image when appropriate and resumes normal exception handling on
error. [Host tests](../tests/c_host_test.c) cover nested evaluation, loading
an image from a getter, forced collection and exceptions.

All new measurements used the interpreter. The default build defines
`XJS_NO_JIT=1`. The CLI and Test262 host report `jit=none` and the Aster
archives contain no ARM dispatch code. The elapsed times below include the
interrupt handler wherever the host installs one.

## Migration checks

The comparison starts at the local interpreter immediately before the
conversion. It included that round's changes to the engine and adapter
on top of `d70c3d2`. Checking out the commit alone gives a different
baseline. The measured change includes the C call path optimizations.

* For 283 source inputs, 217 compiled to byte-for-byte identical images
  and 66 were rejected with matching exit codes. Running the images on
  the opposite version of `xjs-rt` matched status, stdout and stderr for
  all 217. The images cover every header from XJB3 through XJBB.
* The module and hot-path fixtures produced identical bytes on macOS
  ARM64 and ARMv7 Linux under QEMU. Both runtimes loaded the other
  architecture's images. QEMU results are used only for correctness.
* Thirty-two alternating VDOM and JSON evaluations, with collection between
  scripts, stayed under the 8 MiB allocator limit in both orders. The
  maximum was 7,389,083 bytes on M4 and 7,011,707 on ARMv7. This limit
  covers tracked allocations. The Aster viewers use a separate unlimited
  application budget.
* All 103,970 [Test262 variant statuses](test262.md#current-results)
  matched at the migration boundary. After the follow-up fixes, 90
  failures became passes. The other 103,880 statuses stayed the same.
* On the physical board, the ARMv7 compiler and the macOS ARM64 compiler
  emitted identical hot-path and module images. The board also passed
  the CLI self-test and the 116 host smoke variants without JIT.

### Follow-up compatibility checks

Aster's desktop script budget test exposed two existing gaps. A derived
constructor can now bind `this` through a nested arrow that calls `super()`.
An arrow created before the call sees the binding once initialized. Returns
of `undefined` run pending cleanup first. A simple leading `super()` retains
the compact bytecode path. The 217 images above remained byte-identical.
Four new regression cases exercise the new behavior separately.

The original `xjs_vm_create` retains 256 call frames. The optional
`xjs_vm_create_with_frames` accepts 1 to 4,096. Aster's QuickJS adapter
uses the runtime's stack budget at context creation, with one frame per
KiB and limits of 256 and 4,096. Storage is charged to the VM allocator.
The register file remains fixed at 16,384 values. C re-entry has its own
limit. The desktop test reached 4,000 ordinary recursive calls and reported
a catchable `RangeError` on overflow, including on a 512 KiB worker stack.

## CLI execution

The [full table](../README.md#c11-interpreters) gives the per-case
medians. On M4 the old interpreter, C11 interpreter and QuickJS ran in
rotating order for 18 samples per engine per case. The geometric mean
of old time divided by new time was **1.068×**. On the RK3506J the two
interpreters ran seven times per case in alternating order. The 15
medians sum to 15.46 s for XJS and 21.28 s for QuickJS, a ratio of
**1.38×**. The per-case geometric mean of **1.56×** gives each workload
the same weight. Neither ratio predicts UI frame rates.

Both runs used QuickJS 2026-06-04. The XJS CLI used its default subset
without the optional RegExp backend. The Aster adapter and Test262 host
include the standard library. [bench/compare.sh](../bench/compare.sh)
and [bench/interpreters.sh](../bench/interpreters.sh) check output for
every sample. The timers include printing and asynchronous completion
as implemented by each shell. They exclude process startup and initial
parsing, which matter for very short scripts.

## Warm calls

[hot_paths.c](../bench/hot_paths.c) calls a compiled JS function through
the native API of each engine. It discards two warmups, validates every
return value and takes the median of five calls. Both engines use the
same compiler and optimization settings. Times are ms per call, including
all iterations of the selected loop.

| Warm call | ESP32-S3 XJS | ESP32-S3 QJS | S3 QJS/XJS | M4 XJS | M4 QJS | M4 QJS/XJS |
|---|---:|---:|---:|---:|---:|---:|
| parameter bound | 68.790 | 166.340 | **2.42×** | 5.246 | 8.906 | **1.70×** |
| constant bound | 68.790 | 170.091 | **2.47×** | 2.962 | 7.892 | **2.66×** |
| local recursion | 99.277 | 114.950 | **1.16×** | 4.504 | 5.426 | **1.20×** |
| eight calls | 108.393 | 111.256 | **1.03×** | 5.334 | 6.064 | **1.14×** |
| one shape | 39.713 | 62.223 | **1.57×** | 1.526 | 2.528 | **1.66×** |
| alternating | 40.807 | 62.222 | **1.52×** | 1.662 | 2.523 | **1.52×** |
| grouped | 40.803 | 62.223 | **1.52×** | 1.612 | 2.612 | **1.62×** |
| eight fields deep | 96.617 | 133.925 | **1.39×** | 4.925 | 7.684 | **1.56×** |
| reuse object | 38.153 | 63.668 | **1.67×** | 0.902 | 1.673 | **1.85×** |
| allocate objects | 79.398 | 159.526 | **2.01×** | 2.076 | 4.966 | **2.39×** |
| **Geometric mean** | | | **1.61×** | | | **1.68×** |

### Native bindings without the renderer

[host_bindings_xjs.c](../bench/host_bindings_xjs.c) binds directly against
standalone native `include/xjs.h`, while [host_bindings.c](../bench/host_bindings.c)
binds against upstream `quickjs.h`. Both install an
interrupt handler. The host exposes the same prototype methods, opaque
numeric state, a style getter returning the receiver and a text setter
that converts and hashes every byte. There is no DOM tree or CSS engine.
This isolates the API boundary and script work. On Apple M4 (7,000
iterations) and ESP32-S3 (1,000 iterations), standalone native XJS reaches
a **1.83×** and **1.70×** geometric mean speedup respectively (winning all
14 cases on both targets).

| Host binding workload | M4 XJS ms | M4 QJS ms | M4 QJS/XJS | ESP32-S3 XJS ms | ESP32-S3 QJS ms | S3 QJS/XJS |
|---|---:|---:|---:|---:|---:|---:|
| `arithmetic` | 0.040 | 0.168 | **4.20×** | 0.583 | 1.532 | **2.63×** |
| `local-fn` | 0.229 | 0.400 | **1.75×** | 2.064 | 3.006 | **1.46×** |
| `host-fn` | 0.092 | 0.225 | **2.45×** | 1.447 | 2.408 | **1.66×** |
| `method` | 0.141 | 0.283 | **2.01×** | 1.952 | 2.675 | **1.37×** |
| `point` | 0.132 | 0.353 | **2.67×** | 4.157 | 4.648 | **1.12×** |
| `accessors` | 0.283 | 0.581 | **2.05×** | 4.796 | 7.266 | **1.52×** |
| `get-style` | 0.123 | 0.211 | **1.72×** | 1.660 | 2.963 | **1.78×** |
| `set-text` | 0.136 | 0.274 | **2.01×** | 1.941 | 3.388 | **1.75×** |
| `style-set` | 0.228 | 0.387 | **1.70×** | 3.057 | 5.154 | **1.69×** |
| `fixed` | 0.401 | 0.639 | **1.59×** | 7.088 | 9.421 | **1.33×** |
| `concat` | 0.301 | 0.325 | **1.08×** | 4.436 | 21.657 | **4.88×** |
| `three-sets` | 0.411 | 0.732 | **1.78×** | 7.260 | 11.609 | **1.60×** |
| `format` | 1.334 | 1.580 | **1.18×** | 24.049 | 46.022 | **1.91×** |
| `card` | 1.911 | 2.206 | **1.15×** | 58.400 | 65.816 | **1.13×** |
| **Geometric mean** | | | **1.83×** | | | **1.70×** |

A direct C function call is fast on this board. The advantage disappears
when a call must find a native receiver, convert arguments and access
its state. In `three-sets` two style reads and three text writes cross
the binding layer per iteration. The `card` case adds arithmetic, string
concatenation and number formatting. Its time difference is about 1.46 µs
per iteration. That synthetic loop lacks the real DOM mutations and
cannot explain the full cost of updating 24 cards.

## Dynamic UI

These tests use a TL3506-MiniEVM-NAND, RK3506J (three Cortex-A7 cores),
32-bit Linux 6.1.99 and CPU 0 at 1.2 GHz at each accepted start and end.
Aster's headless release viewer uses Roman, packaged built-ins and the
`LINES` debug profile. The C11 VM uses Clang `-O3 -mthumb -fwrapv`.
Aster's adapter and adapted QuickJS 2026-06-04 use their release flags
on ARMv7. The [reproduction commands](rk3506-aster.md#measuring-callbacks-and-rendering)
build the same timing hooks for either engine.

### Holding Aster fixed across the migration

This comparison changes only the linked XJS implementation between the
first two XJS columns. The third column is QuickJS on that same Aster
build. Each of the six engine orders ran once per page, with a fresh
process and 10 s per run. The script accepted 54 runs and retried eight
that exceeded the background CPU limit.

| Workload | Previous interpreter | C11 | QuickJS |
|---|---:|---:|---:|
| Kiosk React, ms/paint in callbacks | 8.737 | 8.760 | 7.375 |
| Kiosk Vue, ms/paint in callbacks | 8.948 | 8.900 | 7.544 |
| Cards, ms/tick | 5.461 | 5.346 | 4.579 |
| Kiosk React, FPS | 22.89 | 23.08 | 24.03 |
| Kiosk Vue, FPS | 25.74 | 25.82 | 26.71 |
| Cards, FPS | 15.43 | 15.53 | 15.73 |

The two Kiosk callback changes are under 1% and small relative to run
variation. The cards median fell 2.1%. All six C11 runs for cards were
between 5.29 and 5.47 ms. The previous range was 5.40 to 5.56 ms.

### Rebuilt viewers

The renderer and embedded images changed during testing. For the
[current Aster numbers](rk3506-aster.md#c11-interpreter-on-2026-12-30)
both viewers were rebuilt from the same local Aster checkout based on
`9629b0e4`. All 19 linked Roman objects matched byte for byte. The
stripped viewers with probes were 6,697,260 and 6,783,156 bytes. The
two engines alternated first position over six rounds. The measurements
below use these 36 runs only. Each value is the median of six run results.

| Page | Callback XJS / QJS, ms | QJS/XJS | Budget for 2×, ms | FPS XJS / QJS |
|---|---:|---:|---:|---:|
| Kiosk React | 8.651 / 7.260 | 0.84× | 3.630 | 23.41 / 24.35 |
| Kiosk Vue | 8.736 / 7.232 | 0.83× | 3.616 | 26.03 / 27.31 |
| `raf-ui-cards` | 5.421 / 4.575 | 0.84× | 2.288 | 15.03 / 15.33 |

For Kiosk the callback number is the mean time inside outermost engine
entries per changed paint over the first 60 intervals. It includes native
bindings, nested JS, nonempty pending jobs and explicit collections.
The cards metric uses cumulative `js_total_ms` divided by completed ticks
in the last complete 20-tick report. The launch paint is excluded.
FPS divides subsequent changed paints by the time remaining in the 10 s
window. Viewports are 1024 × 600, 1280 × 720 and 800 × 480 respectively.

The pages used for timing were unmodified. A separate pixel check froze
animation callbacks at counts 12 and 45, using a fixed clock and disabled
CSS animation for the Kiosk copies. All six XJS frame buffers matched
their QuickJS counterparts by SHA-256. The pixel check is independent of
the timing loop. All timed runs reported zero exceptions. The host's
post-close accounting returned to one block of the reported instance size.

### Frame budget

The [probe](../bench/aster_frame.c) recorded 7,314 changed-paint
intervals after launch. No measured engine call fell outside the pump.
The render column covers `aster_view_render_changes` over **all** of
these intervals, including slow frames. Each entry is a median of
per-run means. The target frame budget is `500 / QuickJS FPS` in ms.

| Page | XJS mean render, ms | QJS mean render, ms | Budget at 2× QJS FPS, ms |
|---|---:|---:|---:|
| React | 30.49 | 30.41 | 20.53 |
| Vue | 26.72 | 26.68 | 18.31 |
| Cards | 33.65 | 33.60 | 32.61 |

With unchanged rendering work and sequential pump and render phases,
rendering alone exceeds the target on each page. Reaching twice the
frame rate would require changes to rendering or scheduling as well
as faster callbacks. For cards, the 10 s XJS run has a mean interval
of 66.58 ms, including waits, and only 5.46 ms inside the measured
engine entries.

### Slow frames

The Kiosk timer updates are a separate cost. In each run the probe
selects the longest wall interval starting 5–7 s after first paint
(carousel) and 7–9 s after first paint (orders), then reports the
callback time in that interval. These windows identify likely timer
events and can include other activity.

| Page | Carousel XJS / QJS, ms | Orders XJS / QJS, ms |
|---|---:|---:|
| React | 41.89 / 43.83 | 249.69 / 225.92 |
| Vue | 125.16 / 125.35 | 121.91 / 115.67 |

### Synchronous native work

A separate diagnostic build timed the outermost C bindings while JS
was running. One run in each order per page gave the following medians
over the first 60 changed paints. The timer subtracts the measured cost
of a pair of adjacent clock reads from each call. Clock calibration
ranged from 0.532 to 0.688 µs. The measurement still adds overhead.
A native call can re-enter JavaScript. These times include that work and
cannot be subtracted from the uninstrumented runs to recover VM time.

| Page | Outer native calls/paint | XJS native ms | QJS native ms | Main operations per paint |
|---|---:|---:|---:|---|
| React | ~625 | 4.64 | 3.97 | 299 path operations, 106 fills, 107 style and 77 numeric assignments |
| Vue | ~625 | 4.57 | 3.83 | Same canvas workload |
| Cards | ~121 | 4.38 | 3.96 | 48 style writes, 24 text updates, 48 style reads and a frame request |

The operation counts in the last column are rounded whole-run averages.
Across the card runs, style writes alone averaged 2.61 ms on XJS and
2.42 ms on QuickJS. Updating text averaged 1.68 and 1.47 ms. These are
useful candidates for shared host optimization. In contrast, the React
orders interval spent only about 5 ms in the instrumented native calls
out of 253 ms of callback time, making JS execution a priority there.

### Sampling the interpreter

On a separate pair of viewers a 137 µs thread-targeted timer sampled the
instruction address while an outer engine entry was active. Profiling
began 140 ms after launch paint. The sample includes calls lasting at
least 0.5 ms. Each engine ran twice per page, once in each order.
The columns give the share of samples in the interpreter function and
its inlined code. Other VM helpers, native calls and libraries remain in
the denominator. Each implementation inlines different amounts of work.

| Page and call duration | XJS `vm_exec_loop_inner` | QuickJS `JS_CallInternal` |
|---|---:|---:|
| React, below 35 ms | 25.0% | 23.8% |
| Vue, below 35 ms | 24.7% | 23.8% |
| Cards, below 35 ms | 10.1% | 9.6% |
| React, 35 ms or more after 7 s | 51.0% | 56.5% |
| Vue, 35 ms or more after 7 s | 40.8% | 53.9% |

On cards `record_attribute_scope_inv`, part of Aster's CSS invalidation
work, accounted for 15.1% of XJS samples and 17.5% of QuickJS samples.
In long React calls the XJS property lookup helper `vm_get_prop_with_recv`
accounted for 6.3%, `vm_run_gc` for 3.0% and `vm_val_equals` for 2.1%.
This suggests different priorities for continuous updates and slow frames.
Sampling overhead affects both duration and frame count. None of the
profiling runs enter the release performance tables.

### Which changes helped on the board?

These are separate experiments on the C11 migration build. The release
tables above do not include them. Each configuration had the same screen
size, 10 s window and frame probe. All accepted runs reported zero
exceptions.

* Coalescing consecutive `MOV` instructions changed median React and Vue
  callbacks from 8.83 and 8.91 ms to 8.71 and 8.83 ms. Fusing comparisons
  and conditional jumps as well gave 8.92 and 8.86 ms. There were 36 valid
  runs in the six possible orders. Neither change consistently improved
  frame rate, so the interpreter retains ordinary dispatch.
* For profile-guided optimization (PGO), Clang collected counters on
  macOS running Coffee React, Music HD React and AI Pet Vue. The ARMv7
  build used profiles for the respective engine only. Kiosk and cards
  were held out. Clang ignored mismatched data for 3 of 1,036 XJS and 23
  of 1,682 QuickJS functions. The following medians cover four orders
  per page, 48 runs. A separate check at callback 12 matched all four
  frame buffers on each page.

| Page | XJS ms | XJS PGO ms | QuickJS ms | QuickJS PGO ms |
|---|---:|---:|---:|---:|
| React | 8.659 | 8.185 | 7.330 | 7.052 |
| Vue | 8.895 | 8.098 | 7.341 | 6.994 |
| Cards | 5.414 | 5.286 | 4.736 | 4.825 |

The largest change on Kiosk was in long turns. Median React orders
callbacks fell from 253 to 214 ms and Vue orders from 122 to 103 ms.
With PGO, XJS delivered 24.08 and 26.70 FPS respectively, compared
with 24.66 and 27.32 FPS for QuickJS. PGO remains optional.

### Separating host and engine costs on cards

A separate Aster experiment reused a sole text node under restricted
conditions, reused numeric CSS buffers, reduced repeated work when
merging invalidation scopes and changed the handling of damage regions.
The same seven host translation units were replaced for each engine in
test viewers only. Each group used four orders and 16 valid runs. The
time is the page's own mean per tick, aggregated by median across runs.

| Group | Viewer | XJS ms | QuickJS ms | XJS FPS | QuickJS FPS |
|---|---|---:|---:|---:|---:|
| 1 | Release | 5.439 | 4.586 | 15.13 | 15.23 |
| 1 | Host changes | 2.394 | 1.978 | 19.10 | 19.41 |
| 2 | Release | 5.454 | 4.675 | 15.08 | 15.33 |
| 2 | Host changes and PGO | 2.269 | 1.933 | 19.35 | 19.46 |

The host changes alone reduced the XJS tick time by 56% and the QuickJS
time by 57%. Dividing 4.675 by 2.269 gives 2.06× across two different
host builds. The matched comparison is 1.933 / 2.269 = **0.85×**. All
four viewers within each group matched at frozen callbacks 1, 9, 20 and
45. These checks cover the selected frames only. The experiment has
not established DOM identity, mutation observation or damage tracking
correctness on other pages. No host changes are part of XJS.

## Launch with packaged scripts

The [startup script](../bench/rk3506-aster.sh) alternated engine order over
nine fresh processes per page per engine. It used an 800 × 600 viewport,
two frames, the same rebuilt viewers and no page sidecars. `JS+DOM` is
the [timer's](../bench/rk_timer.c) wall time minus Aster's measured
prepare and render time, including process launch and close in the
remainder. Aster reports first paint separately. All 36 runs completed
with zero script exceptions.

| Page | JS+DOM XJS / QJS, ms | Slowest XJS, ms | First paint XJS / QJS, ms |
|---|---:|---:|---:|
| Empty | 108.06 / 134.67 | 129.93 | 6.79 / 7.29 |
| `svg-icons` | 137.38 / 164.58 | 153.65 | 48.20 / 50.40 |

All 18 XJS samples were under the 200 ms requirement. This result
depends on the packaged XJB built-ins. Hosts compiling those scripts
from source have a different launch path.

## Reproduce the engine benchmarks

From the XJS root, put QuickJS 2026-06-04 in `bench/quickjs`. Build its
native CLI and generated REPL for the local tests. The XJS engine has
no dependency on that tree. The following Bash commands use it as a
benchmark peer and for standard library support.

```bash
make -C bench/quickjs qjs libquickjs.a
make -j4 test
make hot-paths bindings
XJS_BENCH_RUNS=18 XJS_BENCH_JSON=build/m4.json make bench
```

`XJS_BENCH_BASELINE` can point to an earlier CLI with `--no-jit bench-file`
for a three-way rotation. To cross-compile the same workloads for the
Cortex-A7, set `ARMHF_TOOLCHAIN` to the GNU hard-float toolchain root
and run

```bash
triple=arm-unknown-linux-gnueabihf
prefix="$ARMHF_TOOLCHAIN/bin/$triple"
cc=(clang --target="$triple" --gcc-toolchain="$ARMHF_TOOLCHAIN"
    --sysroot="$ARMHF_TOOLCHAIN/$triple/sysroot")
flags=(-O3 -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -mthumb
       -ffunction-sections -fdata-sections)
link=(-fuse-ld="$prefix-ld" -Wl,--gc-sections -s)
out=build/bench-arm
make -j4 BUILD_DIR="$out" CC="${cc[*]}" AR="$prefix-ar" \
    CFLAGS="${flags[*]}" LDFLAGS="${link[*]}" LDLIBS=-latomic \
    "$out/xjs" "$out/hot_paths" "$out/bindings-xjs" "$out/bindings-qjs"
q=bench/quickjs
"${cc[@]}" "${flags[@]}" -D_GNU_SOURCE -DNDEBUG -DCONFIG_VERSION=\"2026-06-04\" \
    -std=gnu11 -fwrapv -I"$q" "$q"/{qjs,repl,quickjs-libc,libregexp,libunicode,cutils,dtoa}.c \
    "$out/bench-quickjs.o" -lm -lpthread -ldl -latomic "${link[@]}" -o "$out/qjs"
```

Copy the five executables to a working directory on the board, alongside
`bench/cases`, `bench/bindings.sh` and `bench/interpreters.sh`. Keep the
`bench/` directory in the relative paths. Run the following on the board.

```sh
export XJS_DISABLE_JIT=1 XJS_BENCH_RUNS=7 XJS_BENCH_SAMPLES=1
sh bench/interpreters.sh ./xjs ./qjs bench/cases
./hot_paths
sh bench/bindings.sh ./bindings-xjs ./bindings-qjs
```

For Aster, build [separate host and target libraries](rk3506-aster.md#build-and-reproduce).
The [per-run measurements](rk3506-c11.csv) list process order, viewport,
frame count, callback sample count, mean render time over the first 60
intervals (`render_ms`) and over the full window (`all_render_ms`),
timer peaks, heap and CPU load for both UI comparisons. The first paint
counts toward `frames`. The `callback_ms` field uses the page-specific
timer described above. The headless viewers, applications and fonts are
external fixtures.
