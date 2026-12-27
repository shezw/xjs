# XJS on macOS ARM64 · 2026-12-27 to 2026-12-28

The first pass improved parameter-bound loops, nested calls and reads across two common object layouts. The [second pass](#object-allocation-and-deep-reads) measured temporary objects, deep property reads and closure captures against `a3a822f`. The [third pass](#large-graphs-under-an-8-mib-budget) brought the full VDOM and JSON fixtures under the 8 MiB host allocator limit.

## Method

The starting point was XJS `3f79d1d` with the storage changes needed to compile under the current CX compiler. Both XJS builds used the same `cxc2` and Apple Clang 21 with `-O3 -DNDEBUG -fwrapv`. The previous CLI executable predated the current source and returned different results on some scripts, so the tables use a rebuilt baseline. QuickJS came from the local 2026-06-04 checkout. These measurements compare engine implementations on this machine. They cannot isolate the effect of CX versus C.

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

Across all 15 scripts, the sum of the medians for nine alternating CLI runs was effectively flat at 169.36 → 169.70 ms. Separate instrumented runs sampled `iso.heap.mem.peak_bytes` and `iso.heap.gc_runs` after draining microtasks. In the CLI the VM itself lives on the stack. The figures below cover its allocator with no budget limit.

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

The [C host tests](../tests/c_host_test.c) run the original [VDOM](../bench/cases/06_aster_vdom.js) and [JSON](../bench/cases/07_aster_json.js) scripts. Each starts a fresh VM, installs the standard library and checks the single value passed to `console.log`. Both scripts previously returned `XJS_ERR_OOM` at 8 MiB. The table compares completed executions with the preceding pass at a 32 MiB limit. The new peaks were identical at 8 MiB, including with JIT dispatch disabled.

| Fixture | Result | Peak before | Peak now | Reduction | GC runs before → now |
|---|---:|---:|---:|---:|---:|
| 4,000 rows, five VDOM diffs | 40,000 | 16,663,983 B | 6,736,754 B | 59.6% | 6 → 9 |
| 3,000 items, five JSON round trips | 3,302,120 | 20,780,876 B | 7,310,439 B | 64.8% | 5 → 12 |

The custom allocator and `xjs_stats` agreed on each peak. Destruction left zero live blocks. The limit covers VM allocations routed through `XjsMem`. Source files, compiler and module storage outside that allocator, the C stack, native code pages and allocator overhead need their own memory. The two fixtures run separately. A second experiment pinned each fixture's `run` function and called it ten times in the same VM. Each call produced the expected result and the live byte count at return stayed constant.

### Where the savings came from

- VDOM previously grew to 131,072 object slots before freeing a batch of 48,002 objects. The updated CLI reached 52,488 slots and finished with 48,012 live objects. The three main tables grow by half after 2,048 entries. A large object pool nearing capacity can request collection at the next VM safe point. The VM still grows a table if its entries remain live.
- On ARM64, object records went from 112 to 104 bytes and local string records from 32 to 24. Free slots reuse an index field. Live strings compute a hash on first use as a map key. A separate trace link for weak references fits in the auxiliary record.
- The parser caches short unescaped string values in a 512-byte per-parse table. A hit requires matching length and bytes, including after a hash collision. Large JSON writer buffers grow by 25% beyond 64 KiB. The GC accounts for external string buffers in units of eight bytes, so a large serialized result advances the next collection.

### Timing and compatibility

The sum of the 15 per-script medians over 11 alternating CLI runs fell from 174.61 to 164.87 ms. In a separate 31-run check the VDOM median rose from 15.00 to 15.71 ms (+4.7%). JSON fell from 21.72 to 16.53 ms (−23.9%). The class tree was flat at 8.82 → 8.84 ms. The size-optimized runtime's ARM64 `__text` grew by 584 bytes to 68,612 bytes.

The string-key tests exposed a numeric shortcut that made `'1' + 40` return `NaN`. The compiler now distinguishes JavaScript addition from numeric increments and subtraction. Both use the same guarded integer path in native code. XJB4 marks modules using `OP_JS_ADDI` so older readers reject them. The reader still accepts XJB3 and the writer keeps XJB3 for modules without that opcode.

## Reusing one VM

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

After VDOM, explicit GC left **6,275,065 B** allocated. The [heap](../src/heap.cx)
can reuse dead slots, but retains the capacity of its object pool. The VDOM pool
held 52,488 slots and the JSON-only pool held 23,328. On this build the difference
is `29,160 × 104 = 3,032,640` bytes, accounting for 99.9% of the extra 3,035,582 B
over the JSON-only peak.

**Experiment only.** A temporary build shrank unused tails of object, array
and string pools after an explicit host collection, preserving live slot IDs.
After VDOM, tracked usage fell to 383,161 B. VDOM → JSON → VDOM → JSON then
completed at a peak of 7,314,578 B. This experiment leaves a pool large when a
live object occupies a high slot. It is not part of `f997238`.

**Allocator behavior also matters.** [`XjsMem`](../src/mem.cx) charges the net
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

## Verification

- The 15 scripts matched QuickJS and Node/V8 output. The CLI with JIT enabled and disabled, the bytecode-only runtime, and the hot-path tests were also checked against QuickJS.
- The CLI self-tests, C host tests, standard library tests and 15 scripts ran with AddressSanitizer and UndefinedBehaviorSanitizer. Compiler sanitizers check generated C and host code. They do not instrument the JIT's machine instructions.
- The ARM32 entry points passed CX translation and host C compilation. ARM32 execution and device memory use remain unmeasured.

## Linked C host size

To reproduce the [binary size table](../README.md#binary-size), generate
`build/libxjs.c` with the [README commands](../README.md#building-and-verifying).
Run this Bash block from the XJS directory on macOS ARM64. Both variants
compile the same engine at `-Oz`. The second installs the optional library
and links its QuickJS support files. Neither includes the Aster bridge.

```bash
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
flags=(-Oz -DNDEBUG -fwrapv -Wno-parentheses-equality -Iinclude -Isrc
       -I../../cxc0/runtime -Wl,-dead_strip -Wl,-x)
clang "${flags[@]}" build/host.c build/libxjs.c -lm -lpthread -o build/host
clang "${flags[@]}" -DWITH_STDLIB -Ibench/quickjs build/host.c build/libxjs.c \
    src/xjs_stdlib{,_extra}.c bench/quickjs/{libregexp,libunicode,cutils,dtoa}.c \
    -lm -lpthread -o build/host-std
build/host '1 + 2'
build/host-std 'console.log(1 + 2)'
wc -c build/host build/host-std
size -m build/host build/host-std | grep __text
```
