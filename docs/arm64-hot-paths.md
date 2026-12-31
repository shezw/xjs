# XJS on macOS ARM64 · 2026-12-27 to 2026-12-29

> The timing tables in this document predate the C11 migration. See the
> [interpreter comparison](../README.md#performance) for the current build.
> The commands for native and cross builds below use the current sources.

The first pass improved parameter-bound loops, nested calls and reads across two common object layouts. The [second pass](#object-allocation-and-deep-reads) measured temporary objects, deep property reads and closure captures against `a3a822f`. The [third pass](#large-graphs-under-an-8-mib-budget) brought the full VDOM and JSON fixtures under the 8 MiB host allocator limit. The [current tests](#reusing-one-vm) run both fixtures in either order on one VM. See [counted loops and nested calls](#counted-loops-and-nested-calls) for the latest measurements, [the earlier Test262 comparison](#cost-of-the-test262-changes) for the cost of the language changes and [engine binary comparison](#engine-binary-comparison) for the release files.

## Method

The starting point was XJS `3f79d1d` with the storage changes needed to compile under the compiler in use at the time. Both XJS builds used the same `cxc2` and Apple Clang 21 with `-O3 -DNDEBUG -fwrapv`. The previous CLI executable predated the current source and returned different results on some scripts, so the tables use a rebuilt baseline. QuickJS came from the local 2026-06-04 checkout. These measurements compare engine implementations on this machine. They cannot isolate the effect of CX versus C.

## Warm calls from a C host through `a3a822f`

Each engine evaluated the fixture once, then ran two warmups and five timed calls per process. The table reports the median of 25 calls over five processes in shuffled order. All measured calls returned the expected integer. The clock covers the public call API through return, excluding fixture creation, compilation of the script and verification. JIT compilation during a measured call counts toward its time. All times are milliseconds.

| Workload | Argument | JIT before | JIT after | Before / after | Interpreter before | Interpreter after | QuickJS |
|---|---:|---:|---:|---:|---:|---:|---:|
| Parameter bound | 1,000,000 | 19.596 | 2.004 | 9.78× | 12.527 | 12.044 | 8.621 |
| Literal bound | 1,000,000 | 1.719 | 1.804 | 0.95× | 6.721 | 6.646 | 8.644 |
| Numeric transform | 200,000 | 4.513 | 4.277 | 1.06× | 15.005 | 14.134 | 13.043 |
| Nested fib(26) | 26 | 11.862 | 1.175 | 10.10× | 8.322 | 7.952 | 5.778 |
| Local constant bound | 1,000,000 | 1.743 | 1.833 | 0.95× | 6.854 | 6.671 | 9.007 |
| Field updates | 300,000 | 1.625 | 1.638 | 0.99× | 7.734 | 6.861 | 5.626 |
| One field | 250,000 | 0.771 | 0.759 | 1.02× | 2.709 | 2.688 | 2.691 |
| Four fields deep | 250,000 | 1.520 | 1.541 | 0.99× | 4.795 | 4.657 | 3.869 |
| Eight fields deep | 250,000 | 3.814 | 3.952 | 0.97× | 7.801 | 7.682 | 7.701 |
| Alternating layouts | 250,000 | 3.608 | 0.771 | 4.68× | 2.740 | 2.701 | 2.594 |
| Layouts in groups of 128 | 250,000 | 3.826 | 0.866 | 4.42× | 2.714 | 2.764 | 2.712 |
| One call | 75,000 | 2.164 | 0.227 | 9.53× | 1.352 | 1.296 | 1.225 |
| Four calls | 75,000 | 6.520 | 0.747 | 8.72× | 5.216 | 4.907 | 3.005 |
| Eight calls | 75,000 | 14.993 | 2.165 | 6.92× | 12.632 | 10.890 | 6.217 |
| Reuse an object | 100,000 | 0.510 | 0.484 | 1.05× | 2.546 | 2.512 | 2.048 |
| Allocate per iteration | 100,000 | 3.079 | 2.655 | 1.16× | 2.782 | 2.725 | 4.951 |

[The focused C benchmark](../bench/hot_paths.c) runs ten representative cases through the public APIs and checks every return value. The [build commands](../README.md#building-and-verifying) use one process with five timed samples. The table above also uses an instrumented build to turn off JIT dispatch for the interpreter columns. IC counters were collected in separate untimed interpreter runs.

## Whole scripts

The first two columns below are the median of nine fresh CLI runs per build, alternating the order. `bench-file` measures execution through the microtask drain, including JIT work and excluding parsing and startup. The last two columns are a separate run of [compare.sh](../bench/compare.sh), which takes the fastest of three runs and uses a QuickJS module wrapper. Treat small differences as noise.

| Script | Before, ms | After, ms | XJS best, ms | QuickJS best, ms |
|---|---:|---:|---:|---:|
| 01_tight_loop | 17.76 | 17.50 | 17.12 | 88.56 |
| 02_fib32 | 18.02 | 16.19 | 16.00 | 96.91 |
| 03_obj_ic_prop | 12.13 | 11.62 | 10.91 | 30.85 |
| 04_sieve200k | 12.68 | 3.08 | 3.17 | 9.75 |
| 05_physics_f64 | 65.75 | 65.32 | 61.69 | 143.30 |
| 06_aster_vdom | invalid | 16.54 | 17.54 | 23.67 |
| 07_aster_json | 24.65 | 23.73 | 23.57 | 39.00 |
| 08_aster_numeric | 4.71 | 4.83 | 4.23 | 12.12 |
| 09_closures_hof | 14.05 | 7.89 | 7.35 | 8.53 |
| 10_class_dom_tree | 9.48 | 8.81 | 8.58 | 10.67 |
| 11_try_catch_error | 6.84 | 3.99 | 3.74 | 11.57 |
| 12_typed_array_dsp | 2.63 | 1.56 | 1.60 | 6.24 |
| 13_array_str_hof | 1.15 | 1.00 | 0.92 | 1.82 |
| 14_async_promise | 0.61 | 0.58 | 0.59 | 2.88 |
| 15_modern_es_collections | 0.76 | 0.72 | 0.76 | 0.77 |

The baseline returned 0 for the virtual DOM script. Its CLI skipped the single-argument `new Array(n)` path. XJS now returns 40,000, matching QuickJS and Node. Across the remaining 14 scripts, the sum of the per-script medians fell from 191.22 to 166.82 ms (12.8%). That sum depends on this particular workload mix. The nested recursion benchmark and the top-level `fib32` script exercise different call paths.

## What changed and what it costs

- The compiler emits a function prologue after resolving captures. It refreshes writable bounds at the loop step, including after `continue`. Loops without nested functions can bypass the per-iteration close operation.
- ARM64 can load live captures from the isolate register stack. Native calls that may be replayed on bailout exclude upvalue writes. A host interrupt callback keeps the VM on the interpreter path.
- A property read can remember two own-property layouts. The second layout reuses tagged transition fields in the 24-byte IC entry. In one 250,000-read run, tracked misses including setup fell from 250,004 to 6 for alternating layouts and from 1,958 to 6 for grouped layouts. Additional layouts can still cause bailouts.
- The VM remembers a rejected loop and a rejected function entry. `sizeof(VmIsolate)` grew from 20,584 to 20,592 bytes. Every warm test reported eight more bytes in the host allocator peak. These counters exclude compiler scratch storage and native code pages.
- `sizeof(Compiler)` fell from 1,363,688 to 9,448 bytes. Each used nesting depth now gets a stable 4,984-byte scratch scope. It reuses the buffers of previous functions at that depth and grows jump lists on demand. The compiler frees those buffers on success and error. These sizes describe structures, not total stack usage or process RSS.

## Object allocation and deep reads

This pass uses a fresh build of `a3a822f` as the baseline, with the same CX compiler, C flags, workload sizes and 25-sample method as above. Times are in milliseconds. The gains here come from XJS changes. The CX toolchain stayed fixed.

| Warm call | JIT before | JIT after | Before / after | Interpreter before | Interpreter after | QuickJS |
|---|---:|---:|---:|---:|---:|---:|
| Allocate 100,000 two-field objects | 2.619 | 0.980 | 2.67× | 2.640 | 2.591 | 4.885 |
| Update one object 100,000 times | 0.476 | 0.480 | 0.99× | 2.442 | 2.337 | 1.708 |
| One field | 0.758 | 0.669 | 1.13× | 2.669 | 2.523 | 2.585 |
| Four fields deep | 1.499 | 1.211 | 1.24× | 4.539 | 4.478 | 3.732 |
| Eight fields deep | 3.700 | 2.941 | 1.26× | 7.544 | 7.507 | 7.557 |
| Four calls | 0.716 | 0.754 | 0.95× | 4.945 | 4.648 | 3.055 |
| Eight calls | 2.236 | 1.917 | 1.17× | 10.186 | 9.585 | 6.157 |

ARM64 can allocate an ordinary object from a free or unused slot. If growth or collection is due, native code exits before allocation so the VM can refresh the pool base. Cached field additions check the receiver's shape, prototype, descriptors and frozen state. A chained read can keep the intermediate receiver in a register. The VM slot still holds a copy for bailout, and branches entering the next instruction still load the slot.

Open captures now form a list ordered by descending stack position. Closing a scope visits only its captures and checks the next slot. The list reuses the free-list link in each live upvalue. This removed the 256-entry limit that corrupted a returned closure in the [recursion test](../tests/hot_paths.js). `sizeof(VmIsolate)` fell from 20,592 to 19,568 bytes. The ARM64 CLI's `__text` grew from 331,088 to 334,632 bytes.

### Heap use and collection frequency

The host allocator peak for the allocation test fell **89.8%**, from 3,833,841 to 392,177 bytes. Collections rose from 28 to 455 across two warmups and five timed calls. The eight-field fixture retained its object graph and needed a mark stack, so its peak rose from 625,961 to 633,129 bytes. These figures include the host VM allocation and exclude native code pages and compiler scratch memory.

At VM safe points the collection interval now starts at 1,536 allocations, with a lower floor for small budgets. After collection the interval is the larger of that floor and twice the live count. In the [256 KiB host test](../tests/c_host_test.c), the baseline ran out of memory before its first collection. The revised VM created 100,000 objects, retained and verified 25, peaked at 221,449 bytes and collected 259 times. A separate test rejects the mark-stack allocation. The VM reports OOM and preserves the graph until destruction. Weak references are now checked after tracing and before sweep clears the target marks.

### Whole scripts and the 8 MiB target

Across all 15 scripts, the sum of the medians for nine alternating CLI runs was effectively flat at 169.36 → 169.70 ms. Separate instrumented runs sampled `iso.heap.mem.peak_bytes` and `iso.heap.gc_runs` after draining microtasks. In those CLI builds the VM itself lived on the stack. The figures below cover its allocator with no budget limit.

| Script | Median ms before → after | Peak bytes before → after | Collections before → after |
|---|---:|---:|---:|
| 06_aster_vdom | 15.35 → 14.87 | 16,678,565 → 16,693,235 | 3 → 5 |
| 07_aster_json | 21.79 → 23.03 | 20,714,140 → 20,714,140 | 2 → 5 |
| 10_class_dom_tree | 8.14 → 8.50 | 383,793 → 400,177 | 0 → 1 |
| 11_try_catch_error | 4.06 → 4.05 | 2,462,305 → 400,657 | 0 → 10 |
| 13_array_str_hof | 0.88 → 0.92 | 1,109,207 → 267,649 | 0 → 8 |
| 14_async_promise | 0.53 → 0.46 | 1,655,103 → 344,313 | 0 → 9 |
| 15_modern_es_collections | 0.64 → 0.70 | 578,556 → 422,327 | 0 → 4 |

In a 31-run recheck, VDOM went from 17.24 to 16.33 ms, JSON from 24.09 to 24.05 ms and the class tree from 8.88 to 9.18 ms. The class tree remained slightly slower. At this point the VDOM and JSON fixtures still exceeded the 8 MiB target.

## Large graphs under an 8 MiB budget

At `f997238` the [C host tests](../tests/c_host_test.c) ran the original [VDOM](../bench/cases/06_aster_vdom.js) and [JSON](../bench/cases/07_aster_json.js) scripts. Each started a fresh VM, installed the standard library and checked the single value passed to `console.log`. Both scripts previously returned `XJS_ERR_OOM` at 8 MiB. The table compares completed executions with the preceding pass at a 32 MiB limit. The new peaks were identical at 8 MiB, including with JIT dispatch disabled.

| Fixture | Result | Peak before | Peak now | Reduction | GC runs before → now |
|---|---:|---:|---:|---:|---:|
| 4,000 rows, five VDOM diffs | 40,000 | 16,663,983 B | 6,736,754 B | 59.6% | 6 → 9 |
| 3,000 items, five JSON round trips | 3,302,120 | 20,780,876 B | 7,310,439 B | 64.8% | 5 → 12 |

The custom allocator and `xjs_stats` agreed on each peak. Destruction left zero live blocks. The limit covers VM allocations routed through `XjsMem`. Source files, compiler and module storage outside that allocator, the C stack, native code pages and allocator overhead need their own memory. These measurements used separate VMs. A second experiment pinned each fixture's `run` function and called it ten times in the same VM. Each call produced the expected result and the live byte count at return stayed constant.

### Where the savings came from

- VDOM previously grew to 131,072 object slots before freeing a batch of 48,002 objects. The updated CLI reached 52,488 slots and finished with 48,012 live objects. The three main tables grow by half after 2,048 entries. A large object pool nearing capacity can request collection at the next VM safe point. The VM still grows a table if its entries remain live.
- On ARM64, object records went from 112 to 104 bytes and local string records from 32 to 24. Free slots reuse an index field. Live strings compute a hash on first use as a map key. A separate trace link for weak references fits in the auxiliary record.
- The parser caches short unescaped string values in a 512-byte per-parse table. A hit requires matching length and bytes, including after a hash collision. Large JSON writer buffers grow by 25% beyond 64 KiB. The GC accounts for external string buffers in units of eight bytes, so a large serialized result advances the next collection.

### Timing and compatibility

The sum of the 15 per-script medians over 11 alternating CLI runs fell from 174.61 to 164.87 ms. In a separate 31-run check the VDOM median rose from 15.00 to 15.71 ms (+4.7%). JSON fell from 21.72 to 16.53 ms (−23.9%). The class tree was flat at 8.82 → 8.84 ms. The size-optimized runtime's ARM64 `__text` grew by 584 bytes to 68,612 bytes.

The string-key tests exposed a numeric shortcut that made `'1' + 40` return `NaN`. The compiler now distinguishes JavaScript addition from numeric increments and subtraction. Both use the same guarded integer path in native code. XJB4 marks modules using `OP_JS_ADDI` so older readers reject them. At `f997238` the writer kept XJB3 for modules without that opcode. The [current writer](../README.md#building-and-verifying) selects XJB3 through XJBB according to the instructions used.

## Reusing one VM

The [C11 host test](../tests/c_host_test.c) alternates four evaluations on
one VM with an 8 MiB limit and the standard library installed. It calls
`xjs_gc_collect(vm)` between scripts. The first evaluation in each row gives
the fresh-VM peak. The interpreter runs use `xjs_set_jit_enabled(vm, false)`
and reach the same peaks as the default ARM64 runs. A watchdog alone
leaves both JITs enabled. See the [RK3506J tests](rk3506-aster.md)
for the ARM32 figures.

| Evaluation order | First peak | Peak over four evaluations | Remaining budget |
|---|---:|---:|---:|
| JSON → VDOM → JSON → VDOM | 7,320,283 B | 7,321,030 B | 1,067,578 B |
| VDOM → JSON → VDOM → JSON | 6,622,754 B | 7,321,558 B | 1,067,050 B |

Every VDOM evaluation returned 40,000 and every JSON evaluation returned
3,302,120 through the log callback. The host and VM agreed on peak bytes.
The host counted zero live bytes and blocks after each VM was destroyed.

Explicit collection on an idle VM can now shrink the object, array and string
pools. A pool must have at least 2,048 slots and be able to release at least
half its capacity without moving a live entry to a different slot. A successful
resize rebuilds its free list. A high live slot can prevent shrinking. If the
allocator declines the resize, the original pool remains valid. The test pins
a graph across both outcomes and verifies that later allocations preserve it.
Automatic collection keeps the existing pool growth and reuse policy.

### Repeated evaluation and pinned functions

Run `build/c_host_test --stress` after the [C11 build](../README.md#cross-engine-and-c-host-tests)
to alternate the fixtures 32 times. The first variant passes the original
source to `xjs_eval` each time. The second replaces the final log statement
with `run;`, evaluates each source once, pins both returned functions and
checks each `xjs_call` result. The test collects between calls. It runs both
orders with and without JIT dispatch, giving 256 verified results.

| First fixture | Eval peak at 4 | Eval peak at 32 | Pinned peak at 4 | Pinned peak at 32 |
|---|---:|---:|---:|---:|
| VDOM | 7,321,558 B | 7,331,302 B | 7,320,814 B | 7,320,814 B |
| JSON | 7,321,030 B | 7,330,774 B | 7,320,814 B | 7,320,814 B |

Each new evaluation appends compiled code to the shared module and grows
the [VM's inline cache](../src/core/vm.c). Across 14 additional pairs of scripts
the tracked peak rose by 9,744 bytes in either order. With pinned functions
the peak stayed at 7,320,814 bytes. The repeated evaluations triggered 367
collections in 32 runs, compared with 368 for the pinned functions.
A long-lived host can reuse compiled functions for recurring work. The
test checks that the peak stays flat after warmup and that destruction
releases all tracked blocks.

### Baseline at `f997238`

The two fresh-VM checks answer whether each fixture fits on its own. To check
page transitions, a separate C host linked the `f997238` archive, installed
the standard library and captured `console.log`. Each row below starts with
one new VM. In a row with two scripts, call `xjs_eval` twice on that VM with
`xjs_gc_collect` between calls. Record `xjs_stats` after each step. A second run
with a 32 MiB limit measured the completed peak even when the 8 MiB run failed.

| Script order | 8 MiB limit | Peak at 32 MiB |
|---|---|---:|
| JSON → VDOM | Both pass | 7,328,186 B |
| VDOM → JSON | `XJS_ERR_OOM` during JSON | 10,346,021 B |

The same pass/fail pattern held with JIT dispatch disabled. Omitting the
intermediate collection raised the completed VDOM → JSON peak to 15,459,030 B.
VM destruction released all blocks tracked by the host allocator.

After VDOM, explicit GC left **6,275,065 B** allocated. The [heap](../src/core/heap.c)
can reuse dead slots, but retains the capacity of its object pool. The VDOM pool
held 52,488 slots and the JSON-only pool held 23,328. On this build the difference
is `29,160 × 104 = 3,032,640` bytes, accounting for 99.9% of the extra 3,035,582 B
over the JSON-only peak.

**Early prototype.** A temporary build shrank unused tails of object, array
and string pools after an explicit host collection, preserving live slot IDs.
After VDOM, tracked usage fell to 383,161 B. VDOM → JSON → VDOM → JSON then
completed at a peak of 7,314,578 B. This experiment leaves a pool large when a
live object occupies a high slot. It is not part of `f997238`.

**Allocator behavior also matters.** [`XjsMem`](../src/core/mem.c) charges the net
growth of a resize. The VDOM object pool grew from 3,639,168 B to 5,458,752 B.
A host allocator that always allocates the new block before freeing the old
one would briefly need 10,028,414 B including other live allocations. Enforcing
an 8 MiB limit on that allocator failed even for VDOM alone.

### GC time and pauses

An instrumented CLI timed mark and sweep in 41 alternating runs per build
after two discarded runs. The columns compare medians from the preceding
allocation pass and `f997238`. The last column takes the longest collection
in each run, then the median across runs.

| Fixture | Script, ms | Collections | Total GC, ms | Longest GC, ms |
|---|---:|---:|---:|---:|
| VDOM | 17.04 → 17.36 | 5 → 9 | 1.45 → 1.94 | 0.88 → 0.43 |
| JSON | 26.16 → 18.89 | 5 → 12 | 1.81 → 1.55 | 1.39 → 0.39 |

VDOM spent about 0.49 ms more in GC per run. More frequent collections cut
its longest pause roughly in half. These runs use different timing and sampling
from the [README comparison](../README.md#performance).

## Semantic regressions and performance

The baseline is [`f997238`](https://github.com/shezw/xjs/commit/f9972384cb464e6e2828df1b32eceac263672e8f).
Each cell is the median time in milliseconds for 21 fresh `bench-file` runs
on the same M4 at `-O3`. The middle build includes the UTF-16, JSON, BigInt,
binding, class, module and Promise changes through XJB6. The last build (`4dc7048`)
adds generator support, error options, iterators and the [optional RegExp
engine](../README.md#enabling-regexp). Each round shuffles the script and
mode pairs and rotates the three builds for each pair. All 1,890 outputs
matched the corresponding Node and QuickJS results. The last row adds
individual medians. The [cross-engine table](../README.md#performance)
uses the best of three runs.

| Script | Baseline JIT | XJB6 JIT | XJB7 JIT | Baseline interpreter | XJB6 interpreter | XJB7 interpreter |
|---|---:|---:|---:|---:|---:|---:|
| 01_tight_loop | 16.686 | 15.536 | 15.379 | 67.649 | 63.823 | 57.644 |
| 02_fib32 | 15.524 | 15.468 | 15.525 | 116.077 | 116.803 | 124.813 |
| 03_obj_ic_prop | 11.105 | 9.205 | 9.311 | 44.075 | 45.913 | 44.117 |
| 04_sieve200k | 3.080 | 3.057 | 3.284 | 8.340 | 8.749 | 8.204 |
| 05_physics_f64 | 60.029 | 56.661 | 57.988 | 200.734 | 184.597 | 180.539 |
| 06_aster_vdom | 15.029 | 15.635 | 15.561 | 15.297 | 16.129 | 16.108 |
| 07_aster_json | 16.271 | 14.105 | 14.605 | 16.628 | 14.638 | 15.601 |
| 08_aster_numeric | 4.238 | 4.236 | 4.140 | 14.321 | 14.122 | 13.492 |
| 09_closures_hof | 7.057 | 7.463 | 7.317 | 10.601 | 11.589 | 11.059 |
| 10_class_dom_tree | 8.521 | 9.052 | 8.740 | 9.854 | 9.970 | 9.574 |
| 11_try_catch_error | 2.732 | 2.852 | 3.010 | 2.731 | 2.801 | 3.035 |
| 12_typed_array_dsp | 1.446 | 1.390 | 1.394 | 5.987 | 5.247 | 5.020 |
| 13_array_str_hof | 0.939 | 1.132 | 1.210 | 0.955 | 1.119 | 1.196 |
| 14_async_promise | 0.479 | 0.555 | 0.630 | 0.471 | 0.553 | 0.634 |
| 15_modern_es_collections | 0.748 | 0.821 | 0.864 | 0.731 | 0.773 | 0.828 |
| Sum of medians | 163.884 | 157.168 | 158.958 | 514.451 | 496.826 | 491.864 |

Against `f997238`, the sum of medians was 3.0% lower with JIT and
4.4% lower with the interpreter. Relative to the XJB6 build, the sum
was 1.1% higher with JIT and 1.0% lower with the interpreter.
In the latter comparison, the JIT took 1.327 ms longer on floating-point
physics and 0.500 ms longer on JSON. The interpreter saved 6.179 ms on
the tight loop but took 8.010 ms longer on recursive Fibonacci.

Summing each round separately, `4dc7048` ran faster than the
baseline in 19 of 21 rounds in each mode. It ran faster than the XJB6
build in 14 rounds with JIT and 13 with the interpreter. The middle half of
the paired differences against XJB6 ranged from −2.8% to +0.9% with JIT
and from −2.3% to +1.3% with the interpreter. The small aggregate changes
against XJB6 are sensitive to sampling and machine load.

The compiler drops unused copies of assignment results in expression
statements. In `03_obj_ic_prop` this removes two moves per iteration.
The final expression of an evaluated script still returns its value to C.
In `13_array_str_hof`, indexing and search respect UTF-16 offsets. Boolean
searches at the default offset can compare canonical UTF-8 bytes when the
search term cannot split a surrogate pair.

The [VM](../src/core/vm.c) stores `arguments` and `new.target` on the call frame
that owns them. Collection traces each live frame. Returning from an
optimized loop or unwinding a throw exposes the same caller context as an
ordinary return. The frame flags now share the padding before the first
64-bit value. This saves 8 bytes on each of the 256 ARM64 frames.
Suspended async functions retain their captured cells across `await`.
A thenable's getter runs synchronously, while the call to its `then`
method runs as a queued job.

The [module loader](../src/core/module_loader.c) resolves imported names against
local declarations and re-exports. Each lookup visits a given module and
export name at most once. Namespace getters read the current values and
allow hoisted functions to be called while a cycle is being evaluated.
Only modules with top-level `await` or async dependencies are marked async.
The compiler emits one bytecode bundle, so the standalone reader needs
neither a file loader nor a parser for dependencies.

Generator calls bind arguments before suspending at the body. Resumption
restores the saved registers, handlers and pending completion. The VM
serializes async generator requests. Delegation forwards `next`, `throw`
and `return`, and early exit from iteration takes the cleanup path. XJB7
marks these instructions, including the new control flow for `finally`.

### Memory and code size

The first eight object slots can store non-enumerable, writable and
configurable data properties without a separate descriptor record. This
covers common fields such as `Error.message` and `Error.cause`. Other
attributes use the descriptor path. Combining liveness and mark state
leaves the ARM64 sizes at 104 bytes per object and 32 bytes per array.
This change saved 6,912 tracked bytes in the repeated host tests.
In a separate 21-round comparison before and after the slot change, the
exception workload's JIT median fell from 3.620 to 3.302 ms. The later
build ran faster in 20 rounds. The preceding XJB6 build measured 3.054 ms
in this comparison.

The compact standalone runtime grew from 101,128 bytes at `f997238` to
118,024 bytes at XJB6 and 151,256 bytes at `4dc7048`. Its `__text` measured 68,612,
91,312 and 118,080 bytes respectively. Linking the [RegExp backend](../include/xjs_regex.h)
brings that executable to 236,312 bytes with 152,784 bytes of native
instructions. Only the standalone runtime sets `XJS_RUNTIME_ONLY`. The CLI
and C library retain JIT dispatch and embedding hooks.

RegExp objects own their compiled programs. Runtime compilation and matching
charge the VM allocator for programs and scratch space. The adapter tracks
temporary blocks during each call. If an allocation fails during pattern
compilation it stops emission, releases the blocks and propagates the VM's
allocation failure. The host tests cover a 1 MiB budget and inject failures
at 35 allocation or resize positions. The allocator returns to zero live
blocks on VM destruction.

## Dispatch after nested compilation

Test262 harness scripts exercise repeated global evaluation and dynamic
compilation inside a running function. A call to `eval` or `new Function`
can move the module's code, constants, prototypes and inline cache tables.
[`2a5c2d6`](https://github.com/shezw/xjs/commit/2a5c2d6106826c380d349d2ea27fe9fd32c10d1f)
removed stale pointer accesses. Reloading this state on each instruction
also slowed down arithmetic and loops in the interpreter.

[`31009dd`](https://github.com/shezw/xjs/commit/31009ddd43e25f538f1112643e7579095adc352e)
keeps the code pointer and a numeric cache offset through fast instructions.
The VM refreshes the state after slow instructions, frame changes, host
interrupts and collection. The [C test](../tests/c_host_test.c) compiles an
8 KiB script from a loop interrupt and checks the resumed loop's result.
The [Test262 runs](test262.md#measured-baseline) show the same outcome for
each variant before and after this optimization.

The following builds use the same M4, Clang flags and RegExp sources.
The columns show median milliseconds for 21 fresh processes per script
and mode, with the same rotation as the preceding comparison. All 1,890
outputs agreed with Node and QuickJS.

| Script | `4dc7048` JIT | `2a5c2d6` JIT | `31009dd` JIT | `4dc7048` interpreter | `2a5c2d6` interpreter | `31009dd` interpreter |
|---|---:|---:|---:|---:|---:|---:|
| 01_tight_loop | 16.284 | 16.232 | 16.157 | 59.612 | 64.791 | 58.236 |
| 02_fib32 | 15.989 | 16.352 | 16.152 | 129.247 | 132.363 | 128.256 |
| 03_obj_ic_prop | 9.506 | 9.543 | 9.585 | 44.614 | 46.748 | 45.633 |
| 04_sieve200k | 3.397 | 3.609 | 3.437 | 8.309 | 9.564 | 8.370 |
| 05_physics_f64 | 60.256 | 59.706 | 59.538 | 183.714 | 211.235 | 189.248 |
| 06_aster_vdom | 16.431 | 17.431 | 16.587 | 17.863 | 18.266 | 17.543 |
| 07_aster_json | 15.361 | 15.712 | 15.754 | 15.689 | 16.199 | 15.771 |
| 08_aster_numeric | 4.436 | 4.464 | 4.459 | 14.320 | 16.923 | 13.985 |
| 09_closures_hof | 7.441 | 8.068 | 7.306 | 11.574 | 12.038 | 11.427 |
| 10_class_dom_tree | 8.954 | 9.571 | 9.714 | 9.941 | 10.552 | 9.969 |
| 11_try_catch_error | 3.272 | 3.400 | 3.353 | 3.319 | 3.340 | 3.250 |
| 12_typed_array_dsp | 1.494 | 1.462 | 1.475 | 5.403 | 6.130 | 5.469 |
| 13_array_str_hof | 1.291 | 1.282 | 1.274 | 1.249 | 1.256 | 1.224 |
| 14_async_promise | 0.650 | 0.640 | 0.636 | 0.658 | 0.643 | 0.634 |
| 15_modern_es_collections | 0.898 | 0.930 | 0.921 | 0.845 | 0.890 | 0.890 |
| **Sum** | **165.660** | **168.402** | **166.348** | **506.357** | **550.938** | **509.905** |

Relative to `4dc7048`, the sum of the 15 medians increased by **0.42% with
the JIT** and **0.70% with the interpreter**. The largest JIT slowdown was
the class-based DOM tree, from 8.954 to 9.714 ms (+8.5%). The interpreter's
floating-point physics case moved from 183.714 to 189.248 ms (+3.0%).
Compared to `2a5c2d6`, the dispatch change reduced the interpreter sum by
7.45% and the JIT sum by 1.22%. Small differences varied across rounds.

The compact runtime measured 151,240 bytes, including 121,904 bytes of
`__text`. The linked C host with the standard library grew from 416.5 KiB
to 433.0 KiB. The extra Test262 host and module bridge are test-only builds.
The [8 MiB measurements](#reusing-one-vm) use the production C archive.

## Counted loops and nested calls

The 2026-12-29 build of XJS 0.1.0 and [`d70c3d2`](https://github.com/shezw/xjs/commit/d70c3d281874d0f93a5d8779d9ee212e4a0a65d3)
used the same Apple M4, macOS 27.2.1, Apple Clang 21.0.0, `-O3` and RegExp
backend. The previous engine sources are identical to `5391aa4`. To identify
the new sources, `git ls-files include src | xargs cat | shasum -a 256`
prints a digest starting with `f03dc1e55354`.

These six workloads trailed V8 in the previous README. The table reports
median milliseconds over 25 rounds of all 15 [scripts](../bench/cases/).
Each round shuffled the scripts with the same Python `random.Random(8177)`
generator and rotated the engine order one position. The initial order was
previous JIT, new JIT, Node.js 26.3.0 with JIT, previous interpreter and
new interpreter. Each sample used a fresh process and the timers from
[`compare.sh`](../bench/compare.sh). XJS timings include JIT compilation.
All 1,875 outputs matched. The [README](../README.md#performance) gives
a separate best-of-three run that also checks QuickJS and `node --jitless`.

| Workload | Previous JIT | New JIT | V8 JIT | Previous/new | V8/XJS (JIT) | Faster than V8 |
|---|---:|---:|---:|---:|---:|---:|
| Integer loop | 15.683 | 4.626 | 8.625 | 3.39× | 1.86× | 25/25 |
| Object property updates | 9.144 | 1.164 | 6.897 | 7.86× | 5.93× | 25/25 |
| Floating-point physics | 56.370 | 11.647 | 19.238 | 4.84× | 1.65× | 25/25 |
| VDOM build and diff | 17.126 | 8.354 | 9.613 | 2.05× | 1.15× | 25/25 |
| Closures and callbacks | 7.789 | 2.296 | 6.096 | 3.39× | 2.66× | 25/25 |
| Class-based DOM tree | 9.184 | 2.507 | 5.219 | 3.66× | 2.08× | 25/25 |

The six medians sum to 115.296 ms on the previous build and 30.594 ms
on the new build, a 73.5% reduction. The same loop optimization cut 2D
transforms from 4.272 to 0.397 ms. JSON round trips took 15.650 ms in
XJS and 15.217 ms in V8.

Across all 15 scripts, the sum of JIT medians fell from 162.248 to
72.532 ms. The exception workload went in the other direction, from
3.547 to 3.605 ms. A separate 120-pair check also found a small increase
for exceptions with the JIT enabled (3.51 to 3.58 ms) and disabled
(3.44 to 3.50 ms). The typed array DSP interpreter median in that check
went from 5.54 to 5.50 ms.

A separate [C host](../tests/c_host_test.c) comparison alternated both
builds for 15 runs per script using `c_host_test --eval-file`. These wall
times include process startup, standard library installation and parsing.
All six medians improved. Physics went from 247.31 to 15.38 ms and VDOM
went from 31.57 to 16.57 ms.

The [warm call tests](../bench/hot_paths.c) showed smaller trade-offs.
Over 13 paired runs, the median for an eight-call chain fell from 2.134
to 1.960 ms. Local recursion rose from 1.291 to 1.325 ms. Alternating
layouts and eight nested field reads each took about 3% longer.

### What changed

- The [ARM64 emitter](../src/core/jit_arm64.c) keeps the induction variable,
  numeric temporaries and ordinary object fields in registers across a
  straight-line counted loop. Entry checks cover types, shape, aliasing
  and the identity of the square-root function. A failed check uses the
  normal loop body. On integer overflow the VM resumes at the affected
  instruction with earlier writes preserved. Floating-point operations
  keep their original order. The VM now applies JavaScript number
  conversion to nonnumeric `Math.sqrt` arguments.
- The [VM](../src/core/vm.c) and JIT share property cache checks. A second
  shape can enter the cache after native execution starts. An inherited
  read also guards the intermediate prototype. VDOM and class code use
  these paths for repeated reads and method calls. Typed array reads and
  writes check the receiver once before choosing an element operation.
- Closures and methods can resume after a partial native call without
  repeating an update or losing the receiver. Only the first native
  child may write observable state. Deeper calls must be safe to replay.
  The VM initializes a fresh call window only once and preserves a
  resumed one. Accessors, host callbacks and pool growth return to the VM.

### Cost and verification

The timed CLI grew from 904,624 to 940,576 bytes (+4.0%). The compact
`xjs-rt` went from 201,096 to 201,080 bytes. The RegExp runtime stayed
at 286,168 bytes. Both native code sections grew slightly. The
[size table](../README.md#binary-size) includes the linked hosts.
With the [8 MiB allocator](#reusing-one-vm),
32 alternating VDOM and JSON evaluations peaked at 7,343,990 bytes.
Pinned calls peaked at 7,333,502 bytes. Both orders passed in both modes.

The [Test262 host](test262.md#current-results) kept every prior pass and
added four. The compact build passed 1,341 checks. The RegExp build
passed 2,194 checks including the reference engines. AddressSanitizer
and UndefinedBehaviorSanitizer covered the generated C and host code in
1,461 XJS checks. They do not instrument the emitted ARM64 instructions.
The [loop](../tests/hot_paths.js), [call](../tests/semantics.py) and
[C host](../tests/c_host_test.c) regressions exercise guards and recovery.

All 17 recompiled scripts produced byte-identical bundles, and the old
runtime executed each of them. Both CLI builds, both standalone runtimes
and the ARM32 entry point running on the M4 with JIT disabled agreed on
119 earlier XJB3 through XJBB fixtures. The [RK3506J run](rk3506-aster.md)
adds hardware coverage for the ARM32 JIT and standalone runtime.

## Cost of the Test262 changes

This comparison uses the [first full run](test262.md#measured-baseline)
at `31009dd`, the [language fixes](https://github.com/shezw/xjs/commit/af5c9aa002df429acbc7203342306ca7bc634676)
through `af5c9aa` and the [compound assignment optimization](https://github.com/shezw/xjs/commit/5391aa452fc81cc92a9785264b4a2832deb5c3ad)
at `5391aa4`. All three builds used the RegExp-enabled CLI, Apple Clang 21
at `-O3` and the same M4. The rows report median `bench-file` times in
milliseconds over 21 rounds. Each round shuffled the script and mode pairs
and rotated the order of the three builds. All 1,890 outputs matched the
recorded Node and QuickJS results. The [README](../README.md#performance)
uses the best of three runs for cross-engine comparisons.

| Script | `31009dd` JIT | `af5c9aa` JIT | `5391aa4` JIT | `31009dd` interpreter | `af5c9aa` interpreter | `5391aa4` interpreter |
|---|---:|---:|---:|---:|---:|---:|
| 01_tight_loop | 15.589 | 17.564 | 15.784 | 58.875 | 72.014 | 65.013 |
| 02_fib32 | 15.926 | 15.792 | 15.724 | 127.159 | 139.116 | 138.106 |
| 03_obj_ic_prop | 9.345 | 9.512 | 9.421 | 45.131 | 44.716 | 45.596 |
| 04_sieve200k | 3.316 | 3.625 | 3.506 | 8.068 | 9.783 | 9.129 |
| 05_physics_f64 | 57.738 | 58.259 | 56.984 | 187.574 | 198.105 | 207.607 |
| 06_aster_vdom | 16.258 | 17.470 | 17.326 | 16.866 | 17.959 | 18.429 |
| 07_aster_json | 15.035 | 16.153 | 15.995 | 15.065 | 16.236 | 16.390 |
| 08_aster_numeric | 4.274 | 4.376 | 4.314 | 13.619 | 14.394 | 14.286 |
| 09_closures_hof | 7.456 | 8.145 | 7.970 | 11.097 | 11.891 | 11.857 |
| 10_class_dom_tree | 9.525 | 9.331 | 9.187 | 9.618 | 10.313 | 10.182 |
| 11_try_catch_error | 3.136 | 3.626 | 3.564 | 3.210 | 3.631 | 3.620 |
| 12_typed_array_dsp | 1.392 | 1.459 | 1.459 | 5.458 | 5.971 | 5.842 |
| 13_array_str_hof | 1.226 | 1.371 | 1.364 | 1.217 | 1.340 | 1.377 |
| 14_async_promise | 0.618 | 0.657 | 0.633 | 0.606 | 0.635 | 0.634 |
| 15_modern_es_collections | 0.843 | 0.859 | 0.880 | 0.836 | 0.868 | 0.921 |
| **Sum of medians** | **161.677** | **168.199** | **164.111** | **504.399** | **546.972** | **548.989** |

Compared with `31009dd`, the sum of the 15 medians increased **1.51% with the JIT** and **8.84% with the interpreter**. VDOM and JSON added 1.068 ms
and 0.960 ms to the JIT sum. In the interpreter, floating-point physics
added 20.033 ms and recursive Fibonacci added 10.947 ms. These aggregate
figures depend on the workload mix.

Relative to `af5c9aa`, the compiler change reduced the integer loop from
17.564 to 15.784 ms with the JIT and from 72.014 to 65.013 ms with the
interpreter. The JIT sum fell 2.43%. The interpreter sum rose 0.37%,
with a 9.502 ms increase on floating-point physics. Summing the timings
in each round separately, the final build ran faster in 18 of 21 JIT
rounds and 12 of 21 interpreter rounds.

A compound assignment must read its left operand before evaluating the
right one. If `x` starts at 1, `x += (x = 3)` produces 4. The compiler
initially saves the old value in a temporary. Once it has compiled the
whole function, it can remove that copy for a local in a leaf function
without an `arguments` object if the right side only writes temporaries
in a straight line. Calls, control flow and writes to the binding keep
the saved value. The integer loop went from 17 instructions to 16.
The [regressions](../tests/semantics.py) include both a direct write
and a conversion hook that captures and overwrites the local.

The compact runtime grew from 151,240 to 201,096 bytes across the full
comparison. The timed CLI grew from 728,048 to 904,624 bytes. The CLI,
runtime and workers now allocate each isolate through `XjsMem` so the
JIT and module loader can refer to a stable address until their hooks
detach. The CLI counts the isolate, registers and caches once in its
allocator statistics. The C API already stores the isolate inside the
host VM. See the [8 MiB tests](#reusing-one-vm) and the
[linked binary sizes](../README.md#binary-size) for deployment costs.

## Verification

At `5391aa4` both modes of the [Test262 host](test262.md#current-results)
passed the 116 smoke variants. The full run compared all 103,970 variants
by path and mode against the [original baseline](test262.md#measured-baseline)
and retained every previous pass.

- [254 script cases](../tests/semantics.py), [30 RegExp cases](../tests/regexp.py)
  and [77 module graphs](../tests/modules.py) passed 1,016, 120 and 293 XJS
  checks respectively. The compact build passed the 1,309 script and module
  checks. The [CLI, C host and runtime](../README.md#cross-engine-and-c-host-tests)
  have different built-ins and module access.
- The combined runs with Node and QuickJS passed 2,146 checks. The runners
  document the differences in JSON reviver source for duplicate keys,
  namespace ordering for index strings and supported module scenarios.
- The CLI self-tests, standard library, C11 tests, 1,429 XJS checks and
  15 scripts passed with AddressSanitizer and UndefinedBehaviorSanitizer.
  The sanitizers cover generated C and host code. JIT-emitted instructions
  run outside their instrumentation. The QuickJS C adapter passed the
  buffer tests in a separate build. The worker test verified the sum of
  two million transferred records with one, four and eight workers.
- Both CLI builds and both standalone readers accepted XJB3 through XJBB
  fixtures and ran 75 benchmark bundles from five compiler versions. The two
  new XJBB fixtures ran on all four readers. Seven earlier runtime builds
  rejected each one. Upgrade readers before deploying new bytecode.
- The ARM32 CLI and library entry points translated to C and compiled on
  the M4. With JIT disabled, the CLI produced 120 bundles identical to
  the compact ARM64 build, rejected six invalid scripts and ran all 75
  benchmark bundles. See the [on-device results](rk3506-aster.md) for
  execution and memory measurements.

### Cross-compiling the ARMv7 interpreter

Start in the XJS root with the GNU hard-float toolchain on `PATH`. Run the
target on a Cortex-A7 board or with an appropriate Linux sysroot under QEMU.

```sh
make test
triple=arm-unknown-linux-gnueabihf
make -j4 BUILD_DIR=build/armv7 CC=$triple-gcc AR=$triple-ar \
  CFLAGS="-O3 -mcpu=cortex-a7 -mfloat-abi=hard -mfpu=neon-vfpv4 -mthumb"
qemu-arm -cpu cortex-a7 -L "$SYSROOT" build/armv7/xjs --build-info
qemu-arm -cpu cortex-a7 -L "$SYSROOT" build/armv7/xjs compile tests/esm/app.mjs build/armv7/entry.xjb
cmp build/armv7/entry.xjb build/app.xjb
qemu-arm -cpu cortex-a7 -L "$SYSROOT" build/armv7/xjs-rt build/app.xjb
build/xjs-rt build/armv7/entry.xjb
```

## Linked C host size

Run this Bash block from the XJS directory on macOS ARM64. Both variants
compile the same engine at `-Oz`. The second installs the optional library
and links its QuickJS support files. Neither includes the Aster bridge.

```bash
mkdir -p build
cat > build/host.c <<'EOF'
#include "xjs.h"
#include "xjs_stdlib.h"
#include <string.h>

int main(int argc, char **argv) {
    if (argc != 2) return 1;
    XjsConfig cfg = { .memory_limit = 8 * 1024 * 1024 };
    XjsVm *vm = xjs_vm_create(&cfg);
    if (!vm) return XJS_ERR_OOM;
#ifdef WITH_STDLIB
    xjs_install_stdlib(vm);
#endif
    XjsVal result;
    XjsStatus status = xjs_eval(vm, argv[1], strlen(argv[1]), &result);
    if (status == XJS_OK) xjs_drain_microtasks(vm);
    xjs_vm_destroy(vm);
    return status;
}
EOF
flags=(-std=c11 -Oz -DNDEBUG -DXJS_NO_JIT=1 -D_GNU_SOURCE -D_DARWIN_C_SOURCE
       -fwrapv -Iinclude -Isrc -Wl,-dead_strip -Wl,-x)
clang "${flags[@]}" build/host.c src/xjs.c -lm -lpthread -o build/host
clang "${flags[@]}" -DWITH_STDLIB -Ibench/quickjs build/host.c src/xjs.c \
    src/xjs_stdlib{,_extra}.c bench/quickjs/{libregexp,libunicode,cutils,dtoa}.c \
    -lm -lpthread -o build/host-std
build/host '1 + 2'
build/host-std 'console.log(1 + 2)'
wc -c build/host build/host-std
size -m build/host build/host-std | grep __text
```

## Engine binary comparison

The [README](../README.md#engine-comparison) compares release files for ARM64
on macOS. The V8 and JSC files are used only for size measurements.
The current interpreter measurements use the local QuickJS executable.
The historical V8 timing column was collected with Node.js.
For XJS, build the RegExp CLI in [Enabling RegExp](../README.md#enabling-regexp).
Use the same `bench/quickjs/qjs` that runs the benchmarks. The measured
QuickJS build includes the experimental Intl and Temporal code. Its
`--experimental` switch was off during the timings.

The [V8 developer shell](https://v8.dev/docs/d8) comes from the
[14.6.202 ARM64 release archive](https://storage.googleapis.com/chromium-v8/official/canary/v8-mac-arm64-rel-14.6.202.zip).
It links V8 into `d8`. Its two additional runtime files are `icudtl.dat`
(10,822,192 B) and `snapshot_blob.bin` (341,296 B). For
[WebKit revision 331689](https://commits.webkit.org/331689@main), take
the matching shell and framework from the [Tahoe release archive](https://s3-us-west-2.amazonaws.com/minified-archives.webkit.org/mac-tahoe-x86_64-arm64-release/331689@main.zip).
The archive is universal. Extract only ARM64 for comparison.

```bash
s=build/engine-sizes
mkdir -p "$s"
curl -fL 'https://storage.googleapis.com/chromium-v8/official/canary/v8-mac-arm64-rel-14.6.202.zip' -o "$s/v8.zip"
curl -fL 'https://s3-us-west-2.amazonaws.com/minified-archives.webkit.org/mac-tahoe-x86_64-arm64-release/331689@main.zip' -o "$s/webkit.zip"
unzip -o "$s/v8.zip" d8 icudtl.dat snapshot_blob.bin -d "$s"
unzip -p "$s/webkit.zip" Release/jsc > "$s/jsc.fat"
unzip -p "$s/webkit.zip" Release/JavaScriptCore.framework/Versions/A/JavaScriptCore > "$s/JSC.fat"
lipo "$s/jsc.fat" -thin arm64 -output "$s/jsc"
lipo "$s/JSC.fat" -thin arm64 -output "$s/JavaScriptCore"
bins=(build/with-regexp/xjs bench/quickjs/qjs "$s/d8" "$s/jsc" "$s/JavaScriptCore")
wc -c "${bins[@]}" "$s/icudtl.dat" "$s/snapshot_blob.bin"
size -m "${bins[@]}" | grep 'Section __text'
```

The Mach-O column counts file bytes including headers, symbols and data.
The JSC total adds the shell (747,648 B) and framework (53,552,192 B).
Its code column adds their `__text` sections (331,952 B and 26,471,040 B).
The V8 total adds the two data files to the 45,970,560 B shell.
These totals exclude system frameworks, including the system ICU used by JSC.
They measure the listed builds only. Archives, dynamic libraries, source
parsers and optional standard libraries can change the deployment cost.

### QuickJS embedded host

For the smaller embedded comparison, use the same Apple Clang flags and
8 MiB runtime limit as in [Linked C host size](#linked-c-host-size).
This host links QuickJS 2026-06-04 from source without the shell, REPL,
experimental Intl or Temporal. It evaluates one argument, drains jobs
and tears down the VM.

```bash
s=build
cat >"$s/qjs-host.c" <<'EOF'
#include "quickjs.h"
#include <string.h>

int main(int argc, char **argv) {
    if (argc != 2) return 1;
    JSRuntime *rt = JS_NewRuntime();
    if (!rt) return 2;
    JS_SetMemoryLimit(rt, 8 * 1024 * 1024);
    JSContext *ctx = JS_NewContext(rt), *job;
    if (!ctx) { JS_FreeRuntime(rt); return 2; }
    JSValue v = JS_Eval(ctx, argv[1], strlen(argv[1]), "<input>", JS_EVAL_TYPE_GLOBAL);
    int rc = JS_IsException(v) ? -1 : 0;
    JS_FreeValue(ctx, v);
    if (rc == 0) while ((rc = JS_ExecutePendingJob(rt, &job)) > 0) {}
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return rc < 0;
}
EOF
# QuickJS uses GNU asm for ARM yield.
clang "${flags[@]}" -std=gnu11 -Ibench/quickjs -D_GNU_SOURCE \
    -DCONFIG_VERSION=\"$(cat bench/quickjs/VERSION)\" "$s/qjs-host.c" \
    bench/quickjs/{quickjs,libregexp,libunicode,cutils,dtoa}.c -lm -lpthread -o "$s/qjs-host"
"$s/qjs-host" 'if (Math.sqrt(9) !== 3) throw 0'
"$s/qjs-host" 'Promise.resolve(1).then(x=>x+1)'
wc -c "$s/qjs-host"
size -m "$s/qjs-host"|grep __text
```
