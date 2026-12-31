<!--
 XJS Engine
 docs/rk3506-aster.md    2026-12-30
  ______     __  __     ______     ______     __     __
 /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 @link    : https://github.com/shezw/xjs
 @author  : shezw
 @email   : hello@shezw.com

-->
# Aster on RK3506J

The current [C11 build](#build-and-reproduce) uses the interpreter by
default. See [current measurements](c11-interpreter.md#dynamic-ui) for
callback times and frame rates. The historical startup and dynamic UI
tables use the earlier engine with native support compiled in.

Measured on 2026-12-29 and 2026-12-30 on a TL3506-MiniEVM-NAND running 32-bit Linux 6.1.99
on Cortex-A7. The XJS and QuickJS viewers use the same Aster sources,
Roman renderer, Release configuration and `LINES` debug profile. The stripped
ELF files in the startup comparison were 6,803,756 and 6,631,588 bytes
respectively. The XJS executable includes both the compiler and ARM32 JIT.
The older XJS column comes from
the previously installed benchmark binary.

## Startup and first frames

The [C11 interpreter retest](c11-interpreter.md#launch-with-packaged-scripts)
measured 108.06 ms for the empty page and 137.38 ms for `svg-icons`.
The corresponding QuickJS medians were 134.67 ms and 164.58 ms. All
18 XJS samples met the 200 ms target.

### Earlier startup and first-frame checks

The [board script](../bench/rk3506-aster.sh) alternates process order for
nine runs per page and engine. It uses an 800 × 600 headless viewport and
a two-frame limit. JS+DOM is the wall time returned by `rk_timer` minus
`prepare` and `render` summed across the reported view updates. It includes
process overhead and teardown. Aster reports first-frame latency separately.

| JS+DOM, median ms | Previous XJS | QuickJS | XJS with XJB | Saved vs previous | Slowest XJB run |
|---|---:|---:|---:|---:|---:|
| Empty | 588.21 | 130.55 | 127.86 | 460.35 | 130.67 |
| `svg-icons` | 619.82 | 160.51 | 158.87 | 460.95 | 163.09 |

These page, stress and React measurements used the build with three
precompiled standard library scripts. The final build precompiles one
additional 157-byte async iterator helper. The ROM checks, numeric page
probes and watchdog tests below ran on the final board build. The final
macOS build also matched QuickJS byte for byte in all three React apps.
On the board, a separate `time -p` check of the final empty-page build
reported 0.13 s wall time in all nine runs (10 ms resolution).

The acceptance limit was 200 ms for both pages. All 54 runs finished with
zero exceptions. The new XJS and QuickJS timings are close enough that
small differences vary with run order and board load.

The build generated 26 Aster images and four standard library images.
A separate instrumented empty-page run observed 23 Aster script links
and four standard library loads. Every Aster entry returned its original
input address from `xjs_bytecode_view`. The standard library supplied four
aligned ROM spans. No calls to `xjs_eval` occurred on this path.

| React 19 fixture | Viewport | Exceptions | Differing ARGB bytes | XJS peak, bytes | QuickJS peak, bytes |
|---|---:|---:|---:|---:|---:|
| `coffee-react` | 800 × 480 | 0 | 0 | 15,469,472 | 15,917,965 |
| `kiosk-react` | 1024 × 600 | 0 | 0 | 20,781,082 | 21,029,468 |
| `music-hd-react` | 1280 × 720 | 0 | 0 | 13,811,621 | 14,189,202 |

Each pair was compared using `cmp` on the complete first frame, with
four bytes per pixel. The viewer used `--budget-mib unlimited` for the
page comparisons. Its peak includes the application and DOM. These figures
exceed the 8 MiB VM fixture budget below. Animated frames after the first
can vary with the clock.

The React bootstrap failed after the wrapper for `MessagePort.onmessage`
captured a block-local property descriptor. A later class reused the
register before the capture closed. The compiler now closes captured
locals when their scopes exit, including transfers through handlers.
The VM also honors inherited setters on exotic host objects.
[Script regressions](../tests/semantics.py) exercise the descriptor and
control flow. The [C host](../tests/c_host_test.c) checks Proxy trap order
and mutations by inherited getters.

## Dynamic UI on ARMv7

### C11 interpreter on 2026-12-30

Both Aster release viewers use the same 19 Roman object files and the
same [frame probe](../bench/aster_frame.c). Medians come from six
10-second processes per page and engine in alternating order. All 36
accepted runs completed with zero script exceptions. Six attempts were
retried because other processes used over 5% of the board's CPU capacity.

| Page | XJS first ms | QJS first ms | XJS callback ms | QJS callback ms | XJS FPS | QJS FPS |
|---|---:|---:|---:|---:|---:|---:|
| Kiosk React | 1,216.60 | 1,298.78 | 8.65 | 7.26 | 23.41 | 24.35 |
| Kiosk Vue | 581.80 | 589.82 | 8.74 | 7.23 | 26.03 | 27.31 |
| `raf-ui-cards` | 84.07 | 85.95 | 5.42 | 4.58 | 15.03 | 15.33 |

For Kiosk, the callback column covers the first 60 changed paints after
launch, including synchronous native work. The cards use the in-page
timer across complete groups of 20 callbacks. FPS covers all changed
paints after the first. The [interpreter report](c11-interpreter.md#dynamic-ui)
separates engine changes, host call time, rendering and slow frames.
See [measuring callbacks and rendering](#measuring-callbacks-and-rendering)
to reproduce the comparison. Older results below used different renderer
builds, execution modes and observation windows.

### Earlier host calls and short loops on 2026-12-30

Both XJS builds loaded XJB and ran with the Aster watchdog. **Previous**
is the 6,811,948-byte viewer from the first pass below. **Interpreter** uses
`XJS_DISABLE_JIT=1` on the new 6,586,668-byte executable. The stripped
QuickJS executable is 6,631,588 bytes. The new XJS build uses Thumb-2 for
the VM and its helpers and ARM instructions for JIT code.

Each run started a fresh process with the original page. Both tables
use medians. The last two columns compare the new JIT with each
reference using unrounded times or frame rates. Lower time and higher
FPS are better. The 5 s comparison used eight runs per cell.

| 5 s window | Previous JIT | Interpreter | XJS JIT | QuickJS | vs previous | vs QuickJS |
|---|---:|---:|---:|---:|---:|---:|
| Cards, first 60 callbacks, ms/tick | 7.14 | 5.60 | 5.63 | 4.71 | −21.2% | +19.5% |
| Cards FPS | 15.06 | 15.46 | 15.46 | 15.66 | +2.7% | −1.3% |
| Kiosk React FPS | 15.72 | 16.01 | 15.95 | 16.60 | +1.5% | −3.9% |
| Kiosk Vue FPS | 16.38 | 16.70 | 16.50 | 17.20 | +0.8% | −4.0% |

A card callback updates 24 cards. The in-page timer includes synchronous
DOM writes and GC. The new interpreter and JIT saved about 1.5 ms each
compared with the previous JIT. The 0.025 ms difference between them
was smaller than the variation across runs.

The 10 s comparison used six runs per cell. The Kiosk pages reached
both the 6.5 s carousel update and the 9 s kitchen update. All cards
runs reported seven complete batches of 20 callbacks.

| 10 s window | Previous JIT | XJS JIT | QuickJS | vs previous | vs QuickJS |
|---|---:|---:|---:|---:|---:|
| Cards, first 140 callbacks, ms/tick | 7.07 | 5.38 | 4.74 | −24.0% | +13.4% |
| Cards FPS | 15.03 | 15.43 | 15.73 | +2.6% | −1.9% |
| Kiosk React FPS | 14.36 | 14.60 | 15.45 | +1.7% | −5.5% |
| Kiosk Vue FPS | 15.06 | 15.38 | 16.24 | +2.2% | −5.3% |

The [benchmark](../bench/rk3506-ui.sh) used 800 × 480 for cards,
1024 × 600 for React and 1280 × 720 for Vue. FPS counts Roman paints
after the first and divides by the remaining window. The figures
measure headless throughput with `--budget-mib unlimited` and no
display scanout. The six React runs had median first-paint times of
1,506 ms on the previous XJS, 1,369 ms on this build and 1,329 ms on
QuickJS. The measured FPS excludes this difference.

Four-way runs balanced the order and preceding engine in blocks of four.
The three-way series used all six orders. All 150 processes completed
with zero exceptions. Total CPU utilization ranged from 33.90% to
34.27% in the 5 s tests and 34.05% to 34.28% in the 10 s tests.
No run crossed the 36% limit. CPU 0 reported 1.2 GHz at both ends
of every run. Comparing the same page, window and round, the new JIT
delivered more FPS than the previous build in 41 of 42 comparisons.
QuickJS delivered more FPS than the new JIT in all 42.

#### Ordinary repaints and long frames

A separate viewer timed the first 60 repaints after presentation in
three processes per engine and page. Values are medians of the three
per-process means, in ms per repaint. The first four columns measure
outer JS calls including synchronous DOM and Canvas work. Nested calls
count once. The last three columns show the new JIT viewer.

| Page | Previous JS | Interpreter JS | JIT JS | QuickJS JS | View update | Render call | Full interval |
|---|---:|---:|---:|---:|---:|---:|---:|
| Cards | 7.17 | 5.58 | 5.45 | 4.79 | 27.53 | 30.93 | 64.28 |
| Kiosk React | 10.04 | 8.75 | 9.06 | 7.07 | 0.71 | 52.26 | 62.61 |
| Kiosk Vue | 10.44 | 8.90 | 9.20 | 7.21 | 0.60 | 49.89 | 60.25 |

The event pump includes JS and `aster_view_update`. The render call
includes preparation and drawing in `aster_view_render_changes`. The
full interval includes other work, and medians need not add up. On the
cards page, two style flushes and one layout pass took 12.92 and 7.75 ms
per repaint, respectively, within the view update. Kiosk spent over
80% of each ordinary interval in rendering. On both Kiosk pages, the
interpreter used about 0.3 ms less JS time per repaint than the JIT.

Three more 10 s runs per build recorded every interval on the original
Kiosk pages. Each entry below is the median of the longest intervals
starting 5–7 s or 7–9 s after the first paint, respectively. The last
two columns show how much of that interval was in JS and synchronous
host calls. All times are in milliseconds.

| Page and update | Previous | Interpreter | JIT | QuickJS | JIT JS | QuickJS JS |
|---|---:|---:|---:|---:|---:|---:|
| React carousel | 167.43 | 163.54 | 169.32 | 157.10 | 58.46 | 46.95 |
| React orders | 567.98 | 440.38 | 465.29 | 359.91 | 329.10 | 226.81 |
| Vue carousel | 340.11 | 250.85 | 283.26 | 245.56 | 173.96 | 134.55 |
| Vue orders | 350.70 | 268.66 | 284.30 | 245.06 | 154.42 | 115.96 |

The React order update took 103 ms less than on the previous JIT.
It still took 105 ms longer than on QuickJS, with a 102 ms difference
inside JS and synchronous host calls. The render calls took 88.35 and
86.82 ms, respectively. The React carousel took 1.89 ms longer than
on the previous JIT. The Vue carousel and order intervals fell by
57 and 66 ms.

Across 3,263 completed intervals, the median per-run 95th percentile
fell from 84.40 to 77.47 ms on React and from 84.09 to 77.49 ms on
Vue. QuickJS recorded 64.41 and 61.79 ms. Each new JIT and QuickJS
configuration still had a median of six intervals over 100 ms per run.

To check the cause, we delayed the carousel, kitchen timer, or both by
20 s on separate copies. We ran two trials per combination with a
control at the original delays. Delaying only the kitchen timer reduced
the average peak in the later window from 466 to 76 ms on React and
from 284 to 77 ms on Vue. Across both pages, the eight observed kitchen
callbacks took 0–1 ms each. Most work happened in the following UI
update. Both roots subscribe to the order state. React keeps all five
panes mounted, including the hidden member pane with the order list.
We left the apps unchanged for the throughput measurements.

#### What the JIT runs

A Cortex-A7 emulator ran the new ARMv7 code with diagnostic counters.
The watchdog was installed throughout. The counts below describe code
paths. All speed comparisons above came from the RK3506J.

* After first paint on cards, all 59 observed outer JS calls reached
  native code. Of 62 transfers recorded as bailouts, 59 resumed past
  the loop back edge and three followed completed operations with a
  collection pending. Turning the JIT off zeroed all native counters.
* In a second probe over 60 repaints, cards made 7,263 calls through
  the C binding trampoline with either setting. The new JIT reached
  6,891 of them from compiled execution. React and Vue made 37,786
  and 37,739 calls, about 630 per repaint. Compiled code accounted for
  57.6% and 57.7% of these calls. Turning the JIT off changed the totals
  by less than 1%. The counts do not measure time in native code.
* The new VM still performed 1,440 text and 2,880 style writes over
  60 card callbacks. The previous device probe recorded 20 synchronous
  collections inside text updates. The new emulated probe saw none
  there and three VM collections overall.

#### Runtime changes and checks

* ARM32 loops can call selected native methods, use guarded property
  access and concatenate short strings. The VM keeps the receiver and
  closure rooted, checks the interrupt budget and revalidates pointers
  after calls. When a host operation has completed, the interpreter
  resumes at the next instruction without repeating the operation.
* Property caches check prototype links, shadowing and live descriptors.
  Open objects can reuse existing shape transitions to define fields
  and update own slots outside the inline array. Ordinary assignments
  still check inherited setters and non-writable properties. The adapter
  identifies classes whose exotic hooks only intercept indices so named
  CSS setters can use guarded accessors.
* The adapter can finalize an unpublished native wrapper at the last
  host release if it can prove no reference escaped. The tracing
  collector handles published objects and cycles. Short strings share
  256-byte pages. A burst of small strings near a full table can
  request collection at the next safe point.
* All four modes produced identical ARGB hashes at callback 20 on
  cards and on both Kiosk first frames. On separate Kiosk copies, we
  disabled CSS animation and transitions, used 64 ms timestamp steps
  and stopped scheduling callbacks after 12 or 39 calls. At 5.8 s, all
  four checkpoints matched across both new XJS modes and QuickJS on
  the RK3506J and in ARMv7 emulation.

#### Fixed workload and memory

A separate copy of the cards page stopped after 300 callbacks. Each
mode ran four times. The new JIT took 5.52 ms per callback, down 22.3%
from 7.10 ms. The interpreter took 5.59 ms and QuickJS took 4.72 ms.
The new JIT was faster than the previous build in all four rounds.
Its first 60 callbacks took 5.52 ms each and the remaining 240 took
5.51 ms each. All 16 final frame hashes matched. Median tracked heap
peaks were 4,398,716 bytes on the previous build, 4,411,955 with
either new XJS mode and 4,623,237 on QuickJS.

The sustained check ran the three original pages for 40 s in each
mode, once per combination. We used the 8 MiB Aster budget for cards
and the usual unlimited setting for Kiosk. On the new JIT, the first
and next 300 card callbacks averaged 5.31 and 5.34 ms. Tracked memory
peaked at 3.37 MiB for cards, 20.62 MiB for React and 26.49 MiB for
Vue. After page close, all 12 runs retained just the 1,048-byte
Aster instance. These checks measure tracked allocations at close.
They do not measure process shutdown latency or establish a long-term
memory bound.

### First pass on 2026-12-29

The baseline already loaded XJB and ran the ARM32 JIT with the watchdog.
All builds used Aster's headless Roman renderer and the same scripts.
The stripped XJS viewer grew by 8,192 bytes to 6,811,948 bytes. The
QuickJS viewer stayed at 6,631,588 bytes.

| Workload, 5 s | Before (JIT) | New interpreter | New JIT | QuickJS | JIT change |
|---|---:|---:|---:|---:|---:|
| Cards, first 40 callbacks, ms/tick | 11.78 | 7.14 | 7.19 | 4.83 | −39.0% |
| Cards, FPS | 13.95 | 15.05 | 15.06 | 15.66 | +7.9% |
| Kiosk React, FPS | 13.76 | 15.81 | 15.77 | 16.62 | +14.6% |
| Kiosk Vue, FPS | 14.23 | 16.48 | 16.37 | 17.42 | +15.0% |

[The benchmark](../bench/rk3506-ui.sh) used eight fresh processes per cell.
In each block of four rounds every engine ran once in each position and
followed each other engine once. The interpreter used the new binary with
`XJS_DISABLE_JIT=1`. The percentages compare the new JIT with the baseline
using unrounded medians.
The new interpreter and JIT differed by at most 0.12 FPS on
these pages. The shared runtime accounts for most of the improvement.

For the longer window each of the six possible orders ran once per page.
Window length changes which part of the Kiosk animation is sampled.

| Workload, 10 s | Before (JIT) | New JIT | QuickJS | JIT change |
|---|---:|---:|---:|---:|
| Cards, first 40 callbacks, ms/tick | 11.53 | 7.20 | 4.86 | −37.5% |
| Cards, FPS | 14.13 | 15.13 | 15.63 | +7.1% |
| Kiosk React, FPS | 12.59 | 14.37 | 15.47 | +14.1% |
| Kiosk Vue, FPS | 13.15 | 15.06 | 16.24 | +14.5% |

The cards fixture (`raf-ui-cards`, 800 × 480) uses `Date.now()` inside
its animation callback. The first row divides the time for the first 40
callbacks by 40, including synchronous DOM work and GC. Across all complete
20-tick groups in each 10 s run, the median times were 11.49, 7.14 and 4.83
ms/tick for old XJS, new XJS and QuickJS respectively.

Kiosk React ran at 1024 × 600 and Kiosk Vue at 1280 × 720. FPS is the
number of Roman paints after the first, divided by the remaining window
in seconds. This excludes first-frame latency and measures headless
throughput without display scanout. The timed runs used the original
pages with `--budget-mib unlimited`. All 150 retained runs completed with
zero exceptions. In separate pixel checks the complete ARGB buffers matched
QuickJS after 20 card callbacks and on the first frame of both Kiosk apps.

With one core occupied, this three-core board normally reported 34%
CPU usage. The preselected 36% ceiling applied to every engine. The
5 s and 10 s series retained runs at 33.93%–34.87% and 33.95%–34.24%,
respectively. There were 3 retries in the 5 s group and 27 in the 10 s
group. Each retry kept its original position. Two interrupted trials
were logged separately. Only complete page blocks entered the tables.
CPU 0 reported 1.2 GHz at the start and end of each retained run.

Each card update formats 48 numbers for 24 cards. For `toFixed(0..4)`,
XJS scales the binary64 significand by a power of five and rounds once.
Scaled values outside the fast path use the full decimal formatter. A
separate six-run test with only this change measured 8.24 ms/tick.
The VM also avoids a large dispatch frame for host calls, caches property
slots while rechecking descriptors, and avoids tracing the same reachable
DOM wrappers twice. The GC thresholds, memory budget and XJB format are
unchanged.

We also capped card callbacks on temporary copies. At 60 and 300 ticks
both XJS builds peaked at 4,273,247 and 4,398,718 bytes respectively.
All ARGB hashes matched QuickJS at both points. In the uncapped 5 s
runs, XJS completed more work and its peak rose by 49,563 bytes.

Aster's host counters added overhead, so we measured them separately.
In six runs per engine, 60 callbacks made 1,440 text writes and 2,880
style writes. With counters on, callbacks took 7.75 ms on XJS and
5.08 ms on QuickJS. XJS triggered 20 synchronous collections during
text updates and QuickJS triggered none at these safepoints. Time in
`JS_RunGC` and document cleanup averaged 1.04 ms per callback, around
39% of the instrumented gap. This time is included in the text setter.
It does not predict the saving from changing GC policy.

In a separate two-frame check on `svg-icons`, the new XJS build used
156.93 ms median and 160.23 ms maximum for JS+DOM over six runs. The
first-frame hashes matched QuickJS on this page and all three React
fixtures in the startup table.

In a six-run ARMv7 C host test, 30,000 calls that converted objects
to numbers caused 948 native bailouts, down from 29,960. Elapsed time
fell from 260.22 to 249.68 ms. The watchdog fired 29 times in both
builds. The next 512 calls used numeric arguments and all entered
native code without a bailout.

## ARM32 JIT and watchdog

The `js-dom-stress` kernel took 161 ms with the XJS JIT, 1,566 ms with the
XJS interpreter and 795 ms with QuickJS (five-run medians). All 15 runs
produced the same checksum, 367937728. These times exclude page startup.

Five runs per mode used a fresh Aster page and `Date.now()` inside the
script. The first two rows exercise a global binding and an IIFE capture.
The DSP loop performs 64 passes over a 2,048-element Float64Array.
These are application measurements. The separate [C probe](../bench/arm_jit.c)
includes parsing and compilation in its `xjs_eval` time.

| Aster script, median ms | XJS with watchdog | XJS interpreter | QuickJS | Result |
|---|---:|---:|---:|---:|
| Global `fib(30)` | 190 | 2,427 | 1,386 | 832040 |
| IIFE `fib(30)` | 189 | 2,341 | 1,372 | 832040 |
| LCG × 1M | 102 | 724 | 714 | 2085175296 |
| Integer loop × 1M | 26 | 270 | 386 | 3500000 |
| Floating-point loop × 500k | 26 | 170 | 221 | 3749992499.9999995 |
| DSP Float64 | 34 | 178 | 170 | 4173840 |

In a native-enabled build the C API attaches the backend at VM creation. ARMv7 Linux
requires ARM-state integer division and double-precision VFP. Both JITs
share a budget of 4,096 function entries and loop back edges with the
interpreter. A poll saves live frames and resumes in the VM before entering
the host. `xjs_jit_stats` counts these exits separately. Its `bailouts`
counter also includes transfers back to the interpreter after a loop
has run past its last back edge. Use the resume PC to distinguish them
from a failed guard inside the loop.
Use `xjs_set_jit_enabled(vm, false)` for an interpreter comparison, or
`XJS_DISABLE_JIT=1` for the Aster adapter. Neither removes the watchdog.

On ARM32, eight consecutive exits in the first eight bytecode positions
reduce entry attempts to one in 32 for calls with no arguments or a
nonnumeric first argument. A numeric first argument retries immediately.
The counter occupies a former padding byte. A partial call still resumes
at its exit PC, and interrupt polls clear the counter. The interpreter
continues polling while an entry is skipped.

The native multiply path promotes signed overflow to binary64. Bitwise
operations then truncate the rounded number modulo 2^32. Replacing the
product with 32-bit integer multiplication would change the sequence.
The native recursive path checks callee identity at runtime so rebinding
a global or a captured cell still takes effect.

The guarded C probe returned 832040 with 657 callback polls for each
`fib(30)` form and 2085175296 with 244 polls for the million-step LCG.
All three had zero ordinary bailouts. Aster stopped a non-terminating
script at both 120 ms and the default one-second limit. The five-second
external timeout was a fallback in the test harness.

## Using precompiled scripts

The [C11 API](../include/xjs.h) accepts trusted compiler output from a
little-endian host. This example compiles a non-module script, installs
it in an existing VM, executes it once and frees the input copy.

```c
#include "xjs.h"
#include <string.h>

XjsStatus run_image(XjsVm *vm, const char *source, XjsVal *out) {
    uint8_t *bytes = NULL;
    size_t size = 0;
    XjsStatus st = xjs_compile_bytecode(source, strlen(source), &bytes, &size);
    if (st == XJS_OK) st = xjs_load_bytecode(vm, bytes, size, out);
    xjs_free_bytecode(bytes);
    return st;
}
```

- `xjs_compile_bytecode_for` uses a VM's regexp driver, debug settings and
  syntax diagnostics. Compilation leaves existing script bindings alone.
- Use `xjs_link_bytecode` followed by `xjs_eval_compiled` for deferred
  execution. Each image maps local atoms, globals, prototypes, template
  sites and inline caches into the existing module. Entries belong to that VM.
- `xjs_load_bytecode_ex` and `xjs_link_bytecode` accept `XJS_BYTECODE_ROM_DATA`.
  Keep the bytes immutable and alive until VM destruction. New images pad
  the instruction count to an even number. Align the image to eight bytes
  so both the instruction and constant sections can be read in place.
  Misaligned sections use a private copy. Metadata still requires memory.
- The 40-byte header and fixed-width records contain no pointers. The
  [loader](../src/core/xjb.c) checks sizes and relocation operands.
  Treat images as executable code from a trusted producer. Compiler and
  module storage, JIT pages and host allocations are outside the VM heap cap.
- Rebuild all old `XJSB` wrappers; they are rejected by the current loader.
  `XJSJ` and `XJSU` remain separate storage formats, and XJB and upstream
  QuickJS bytecode have separate readers. `xjs_compile_bytecode_for` /
  `xjs_link_bytecode` cover scripts; use the module loader for module graphs.
- `ASTER_BUILTIN_DEBUG_INFO=LINES` keeps line markers. `FULL` also
  preserves function source for inspection. `NONE` omits both. The
  initialization test passed with each profile on macOS.

## Build and reproduce

Start in the XJS repository. Set `ASTER` to the Aster checkout and
`ARMHF_TOOLCHAIN` to the directory containing `bin/arm-unknown-linux-gnueabihf-*`.
Compile [src/xjs.c](../src/xjs.c) once for the host tool archive and once for
the ARMv7 target archive. It defaults to the interpreter and Thumb-2 on
Cortex-A7. For an optional build with native backends use `-DXJS_ENABLE_JIT=1`
instead of `-DXJS_NO_JIT=1`.

```bash
mkdir -p build/aster-libs/host build/aster-libs/armv7-Linux
cc -std=c11 -O3 -fwrapv -DNDEBUG -DXJS_NO_JIT=1 -Iinclude -Isrc \
  -c src/xjs.c -o build/aster-libs/host/libxjs.o
ar rcs build/aster-libs/host/libxjs.a build/aster-libs/host/libxjs.o

triple=arm-unknown-linux-gnueabihf
clang --target="$triple" --gcc-toolchain="$ARMHF_TOOLCHAIN" \
  --sysroot="$ARMHF_TOOLCHAIN/$triple/sysroot" \
  -mcpu=cortex-a7 -mfloat-abi=hard -mfpu=neon-vfpv4 -mthumb \
  -std=c11 -O3 -fwrapv -DNDEBUG -DXJS_NO_JIT=1 -Iinclude -Isrc \
  -c src/xjs.c -o build/aster-libs/armv7-Linux/libxjs.o
"$ARMHF_TOOLCHAIN/bin/$triple-ar" rcs build/aster-libs/armv7-Linux/libxjs.a \
  build/aster-libs/armv7-Linux/libxjs.o
export ASTER_XJS_HOST_LIB="$PWD/build/aster-libs/host/libxjs.a"
export ASTER_XJS_TARGET_LIB="$PWD/build/aster-libs/armv7-Linux/libxjs.a"
cmake -S "$ASTER" -B build/aster-armv7 \
  -DCMAKE_TOOLCHAIN_FILE="$ASTER/../satellite/linux-fbdev/armhf-clang.cmake" \
  -DCMAKE_BUILD_TYPE=Release -DASTER_PROFILE=DESKTOP_FULL \
  -DCMAKE_C_FLAGS="-mcpu=cortex-a7 -mfloat-abi=hard -mfpu=neon-vfpv4" \
  -DCMAKE_CXX_FLAGS="-mcpu=cortex-a7 -mfloat-abi=hard -mfpu=neon-vfpv4" \
  -DASTER_JS_ENGINE=XJS -DASTER_XJS_ROOT="$PWD" \
  -DASTER_XJS_HOST_LIB="$ASTER_XJS_HOST_LIB" -DASTER_XJS_TARGET_LIB="$ASTER_XJS_TARGET_LIB" \
  -DASTER_BUILTIN_DEBUG_INFO=LINES -DASTER_HEADLESS_ONLY=ON \
  -DASTER_BACKEND_ROMAN=ON -DASTER_ROMAN_ROOT="$PWD/../../libs/roman" \
  -DASTER_BACKEND_CAIRO=OFF -DASTER_BACKEND_THORVG=OFF -DASTER_BACKEND_GPU=OFF \
  -DENABLE_IFRAME=OFF -DASTER_PBT_JIT_ENABLE=OFF -DWEBP_ENABLE=OFF -DWOFF2_ENABLE=OFF \
  -DNET_ENABLE=OFF -DHTTP_ENABLE=OFF -DTLS_ENABLE=OFF -DASTER_INDEXED_DB=OFF \
  -DASTER_POSIX_STORAGE=OFF -DENABLE_SHARED_ASTER=OFF -DASTER_SYSTEM_INTL=OFF
cmake --build build/aster-armv7 --parallel 6 --target aster_view_demo aster_document \
  aster_script_initialization_test aster_script_turn_budget_test
```

Aster needs its regular dependency cache and native build tools. Configure a
second build directory with `-DASTER_JS_ENGINE=QUICKJS` for the reference.
The native builtin compiler links the host archive. The Aster executable
links the target archive. Cross configuration rejects identical archive
paths. A native-only build can continue to use `build/libxjs.a`.

Place the two viewers under the names `aster_xjs` and `aster_qjs` alongside
the XJS `aster_document` executable. The fixture directory needs the board's
`rk_timer`, `apps/svg-icons`, the LCG edition of `apps/js-dom-stress`
(checksum 367937728), and the React builds under `apps/coffee-machine/dist/react`,
`apps/chinese-kiosk/dist/react` and `apps/music-player/dist/react-hd`.
The last argument is optional. Omit it for a two-engine comparison.
Run from an isolated writable scratch directory on the target.

```sh
TMPDIR="$PWD" sh ./rk3506-aster.sh "$FIXTURES" "$BIN" "$PREVIOUS_XJS"
```

For just the two launch cases you need the viewers, a monotonic timer
and `apps/svg-icons/index.html`. To build [rk_timer](../bench/rk_timer.c)
on the development machine and use the smaller fixture set, run

```bash
"$ARMHF_TOOLCHAIN/bin/arm-unknown-linux-gnueabihf-gcc" -std=c11 -O2 \
  -mcpu=cortex-a7 -mfloat-abi=hard -mfpu=neon-vfpv4 -mthumb \
  bench/rk_timer.c -o build/rk_timer
```

Put the timer in `$FIXTURES` on the board, then run

```sh
XJS_STARTUP_ONLY=1 TMPDIR="$PWD" sh ./rk3506-aster.sh "$FIXTURES" "$BIN"
```

The script checks the nine-run median of each new XJS case against
200 ms. It reports first-frame latency separately in `first_ms`.

For dynamic UI, use [rk3506-ui.sh](../bench/rk3506-ui.sh) with a flat
page directory. The cards fixture must emit `ANIM_STAT` every 20 ticks.
Set `PREVIOUS_XJS` to an earlier viewer for a three-engine comparison.
Omitting it runs two engines in alternating order. The defaults are six
rounds, `XJS_UI_MS=5000` and `XJS_DISABLE_JIT=1`. With a native-enabled
binary, set `XJS_DISABLE_JIT=0` to compare its two execution modes.
For the historical four-mode rotation also supply the previous viewer
and set `XJS_UI_ALL=1`. The cards page reports `mean_ms` across all
complete 20-tick groups and `worst20_ms` for the slowest group.

Set `XJS_UI_STAGES=1` to append `update_ms`, `prepare_ms` and `render_ms`.
The script averages each Aster profiler field over paints after the first.
It rejects a run if any of those paints lacks a field. These fields cover
the view update and renderer. Use the page's own timer for callback time.
An omitted flag preserves the original 16 columns.

The script prints timed rows to stdout and frame hashes to stderr.
On Linux it samples aggregate CPU usage across the viewer process
lifetime and reads the frequency of CPU 0 at the start and end.
A dash indicates missing data. The optional `XJS_UI_MAX_BUSY` limit
defaults to 0 (disabled). A run over the limit goes to stderr with the
prefix `busy`. The script retries the same engine in the same position
after two seconds and stops after 12 unsuccessful attempts. On this
three-core board one busy core used about 34% of total capacity.
For shared boards, `XJS_UI_RETRY_IDLE=3` waits after a rejected run until
two consecutive two-second samples show at most 3% CPU usage. This
optional wait stops after four minutes. The default of 0 disables it.

```sh
export TMPDIR="$PWD" XJS_DISABLE_JIT=1 XJS_UI_MS=10000 XJS_UI_STAGES=1
kiosk="$FIXTURES/apps/chinese-kiosk/dist"
sh ./rk3506-ui.sh raf /tmp/xjs-anim/raf-ui-cards "$BIN/aster_xjs" "$BIN/aster_qjs" "$PREVIOUS_XJS"
sh ./rk3506-ui.sh react "$kiosk/react" "$BIN/aster_xjs" "$BIN/aster_qjs" "$PREVIOUS_XJS"
sh ./rk3506-ui.sh vue "$kiosk/vue" "$BIN/aster_xjs" "$BIN/aster_qjs" "$PREVIOUS_XJS"
```

### Measuring callbacks and rendering

The [C11 results](c11-interpreter.md#dynamic-ui) use two extra Linux viewers.
The [probe builder](../bench/build_frame_probe.py) reads each Aster Unix
Makefiles build, instruments the pump, rendering and wait calls in memory,
then relinks the viewer with [GNU ld wrappers](../bench/aster_frame.c).
It leaves the Aster checkout and both original executables untouched.
Use matching Aster and renderer revisions for all viewers. Build the second
tree as described above with `-DASTER_JS_ENGINE=QUICKJS`.

```sh
python3 bench/build_frame_probe.py build/aster-armv7 build/view-xjs
python3 bench/build_frame_probe.py build/aster-armv7-qjs build/view-qjs
```

For a third engine, run the first command with a new output name and
`--libxjs /path/to/earlier/target/libxjs.a`. This comparison requires the
same C ABI and embedded bytecode format. Transfer the probe viewers and
[rk3506-ui.sh](../bench/rk3506-ui.sh) to a writable directory on the board.
With the fixtures available on the target, run

```sh
export TMPDIR="$PWD" XJS_DISABLE_JIT=1 XJS_UI_MS=10000 XJS_UI_ROUNDS=6
export XJS_UI_PROBE=1 XJS_UI_STAGES=0 XJS_UI_MAX_EXTERNAL=5 XJS_UI_RETRY_IDLE=4
kiosk="$FIXTURES/apps/chinese-kiosk/dist"
sh ./rk3506-ui.sh react "$kiosk/react" ./view-xjs ./view-qjs >react.txt
sh ./rk3506-ui.sh vue "$kiosk/vue" ./view-xjs ./view-qjs >vue.txt
sh ./rk3506-ui.sh raf /tmp/xjs-anim/raf-ui-cards ./view-xjs ./view-qjs >raf.txt
```

`XJS_UI_MAX_EXTERNAL` subtracts the shell's increase in waited-for child CPU
ticks from the machine's busy ticks, then divides by all CPU ticks over the
run. It estimates load outside the viewer. The predeclared limit rejects
a busy sample before looking at frame times. The probe adds `intervals`,
`js_ms`, `view_render_ms`, `carousel_js_ms` and `orders_js_ms`.
Use `js_ms` for Kiosk and `mean_ms` for the cards. Take the median per
engine **after** computing each run's means. Use the event columns only
when the page ran through the corresponding timer window.

### Additional checks

Rebuild the standard library objects along with the core archive. The
standalone [host checks](../tests/c_host_test.c) run without Aster:

```bash
make -j4 check
build/c_host_test --stress
```

For a VM-only check of a native-enabled build, link [arm_jit.c](../bench/arm_jit.c) on the host
or cross-compile it for the board. The probe checks results and native
dispatch counts. Run the binary on the corresponding machine.

```bash
cc -std=c11 -O2 -Iinclude bench/arm_jit.c "$ASTER_XJS_HOST_LIB" -lm -o build/aster-libs/host/arm_jit
triple=arm-unknown-linux-gnueabihf
clang --target="$triple" --gcc-toolchain="$ARMHF_TOOLCHAIN" \
  --sysroot="$ARMHF_TOOLCHAIN/$triple/sysroot" -fuse-ld="$ARMHF_TOOLCHAIN/bin/$triple-ld" \
  -mcpu=cortex-a7 -mfloat-abi=hard -mfpu=neon-vfpv4 -std=c11 -O3 -Iinclude \
  bench/arm_jit.c "$ASTER_XJS_TARGET_LIB" -Wl,--gc-sections -lm -o build/aster-libs/armv7-Linux/arm_jit
```

## Regression coverage

With the 2026-12-30 libraries, the [C host tests](../tests/c_host_test.c)
exercise nested evaluation, GC, interrupt handler replacement, throws
inside setters, escaping and cyclic wrappers, and class table limits.
The [standard library tests](../tests/stdlib_test.c) cover overwritten
Math functions and property changes along the prototype chain. The
8 MiB stress suite ran both page orders under both execution modes,
using both evaluation and calls for 32 repetitions per combination.
Peak tracked usage was 7,008,859 bytes under ARMv7 Cortex-A7 emulation
and 7,384,339 bytes on Apple M4. These are C host measurements.

In a focused ARMv7 Test262 run under emulation, both builds and both
execution modes passed 4,297 of 4,319 variants, including all 116 smoke
variants. The same 22 failures remained in `Object.defineProperty`,
`for` and `while`. The full M4 comparison used 103,970 variants per mode
at Test262 revision `3bdf15a6e2`. Both modes had 84,732 passes, 11,488
failures, 14 out-of-memory results and 7,736 skips, with no status
changes from the previous build. Separate randomized property and
prototype-chain tests matched V8 at 9,216 checkpoints on M4 and in
ARMv7 emulation.

The M4 compiler also reproduced 228 saved bytecode files byte for
byte. On an emulated Cortex-A7, all 228 new and 228 older images
matched the expected output in `xjs-rt`, the ARM32 CLI with and
without JIT, and a C host loading ROM data with and without JIT.
Both C host modes also passed source evaluation. The images spanned
XJB3 through XJBB. One extra saved script needs `Proxy`. It passed all
four C host paths with the standard library installed. Both CLI modes
and `xjs-rt` reported the same ReferenceError as the previous release.

The C host and standard library also passed ASan and UBSan on the M4.
Both ARMv7 Aster initialization and script turn budget tests passed under
emulation with JIT on and off. Each pair of distributed libraries
relinked the viewer and those two tests byte for byte on its own target.

The earlier 2026-12-29 checks included the following.

- 228 scripts compiled on Apple Silicon were checked on ARMv7 using
  `xjs-rt`, the CLI in both modes and the C host loading the images.
  Source evaluation in the C host matched the same expectations.
- [Test262 smoke](test262.md#smoke-results-by-execution-environment) passed
  116/116 on RK3506J in each mode. The full Test262 comparison ran on M4.
- The C host with the optional library passed the 8 MiB stress suite.
  Each of the eight combinations alternated VDOM and JSON 32 times,
  with explicit collection between scripts. The maximum tracked peak
  was 6,959,734 bytes with all four factories loaded from ROM. Both the
  initialization and turn-budget Aster tests passed on the board.
