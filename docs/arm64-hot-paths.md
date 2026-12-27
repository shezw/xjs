# XJS on macOS ARM64 · 2026-12-27

The largest gains came from keeping parameter-bound loops, nested calls and two common object layouts in native code. A deeper chain of field reads showed little change. The cost of allocating a new object on every iteration still dominates the cost of updating one object repeatedly.

## Method

The starting point was XJS `3f79d1d` with the storage changes needed to compile under the current CX compiler. Both XJS builds used the same `cxc2` and Apple Clang 21 with `-O3 -DNDEBUG -fwrapv`. The previous CLI executable predated the current source and returned different results on some scripts, so the tables use a rebuilt baseline. QuickJS came from the local 2026-06-04 checkout. These measurements compare engine implementations on this machine. They cannot isolate the effect of CX versus C.

## Warm calls from a C host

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

[The focused C benchmark](../bench/hot_paths.c) runs eight representative cases through the public APIs and checks every return value. The [build commands](../README.md#building-and-verifying) use one process with five timed samples. The table above also uses an instrumented build to turn off JIT dispatch for the interpreter columns. IC counters were collected in separate untimed interpreter runs.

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

## Verification

- The 15 scripts matched QuickJS and Node/V8 output. The CLI with JIT enabled and disabled, the bytecode-only runtime, and the hot-path tests were also checked against QuickJS.
- The CLI self-tests, C host tests, standard library tests and 15 scripts ran with AddressSanitizer and UndefinedBehaviorSanitizer. Compiler sanitizers check generated C and host code. They do not instrument the JIT's machine instructions.
- The ARM32 entry points passed CX translation and host C compilation. ARM32 execution and device memory use remain unmeasured.
