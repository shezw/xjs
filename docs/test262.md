<!--
    XJS Engine
    docs/test262.md    2026-12-29
     ______     __  __     ______     ______     __     __
    /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
    \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
     \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
      \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com

    @link    : https://shezw.com
    @author  : shezw
    @email   : hello@shezw.com
-->

# Test262 on XJS

XJS uses the official [TC39 suite](https://github.com/tc39/test262/tree/3bdf15a6e251c469fea90cc613486b84272785a7)
as an optional Git submodule at `tests/test262`. The normal engine, C archive and
standalone runtime build without it. Test262 measures many editions of ECMAScript
and includes proposals and staging tests. This snapshot does not give an ES2022
conformance percentage.

## Run the smoke suite

Use the [C11 build](../README.md#building-and-verifying), Python 3.9 or
later, PyYAML and QuickJS support sources for the standard library.
The smoke suite needs no separate QuickJS or Node executable.

```sh
git submodule update --init --depth 1 -- tests/test262
python3 -m pip install PyYAML
make test262
```

[build_test262.sh](../tests/build_test262.sh) also accepts an output
directory and forwards it to `make test262-host`. Pass `CC`, `QJS_DIR`
or `CFLAGS` in the environment. Select the same directory with
`--build DIR` on the suite runner or `XJS_BUILD_DIR=DIR` for its tests.
The [runner checks](../tests/test262_runner_test.py) include synthetic failures
to verify that a wrong error type, a wrong phase, a failing helper or duplicate
async completion cannot pass. They also check that an equal number of fixes
and regressions produces a failing comparison.

With no paths or feature filters, the [runner](../tests/run_test262.py) selects
[64 files](../tests/test262-smoke.txt) with 116 variants. The smoke set exercises
the harness, UTF-16, BigInt, JSON, DataView, RegExp, bindings, private fields,
generators, promises, module dependencies, top-level await, computed keys,
resource cleanup, buffer detachment and nonblocking Atomics. It also includes
negative tests for each error phase. Treat this curated set as a regression
check. It has no statistical interpretation.

## Choose tests and reproduce a failure

Paths start under `tests/test262/test/`. An optional leading `test/` is accepted.
Files and directories can be combined. Repeating `--feature` selects the union
of the tags. A feature filter on its own searches the whole checkout.
`--shard I/N` takes every Nth file in sorted order starting at I (one-based)
before applying feature and mode filters. All variants of a file stay together.

```bash
python3 -B tests/run_test262.py harness
python3 -B tests/run_test262.py built-ins/DataView/prototype/getFloat32/negative-byteoffset-throws.js --mode strict --verbose
python3 -B tests/run_test262.py language/module-code --mode module --report build/modules.json
python3 -B tests/run_test262.py --feature BigInt --shard 1/4 --list
python3 -B tests/run_test262.py --all --jobs 4 --timeout 7 --report build/all.json
```

The full run currently exits with status 1. The JSON file records the
suite revision, engine, effective JIT setting, command, counts, skip reasons
and one result per `(path, mode)`. Re-run the reported path with its `--mode`
and the same engine. Use `--verbose` for all outcomes. Otherwise the console
shows up to twelve failures plus progress and totals.

To compare a change, keep an earlier report, rebuild and repeat the same
selection. For example, after producing `build/all.json` as above, run

```bash
bash tests/build_test262.sh
python3 -B tests/run_test262.py --all --jobs 4 --timeout 7 --baseline build/all.json --report build/after.json
```

The baseline must match the Test262 revision, engine, JIT setting and exact set
of paths and modes. Comparison is per variant, so gains cannot offset lost
passes. A new skip or resource failure fails the comparison. Reaching a normal
test failure after a resource or infrastructure error is allowed. Crashes,
timeouts, broken harness scripts and runner errors always fail. Keep the old
and new reports separate.

| Exit | Meaning |
|---|---|
| 0 | All executed variants passed, a comparison found no regressions, or a listing succeeded |
| 1 | Test failures, resource failures or regressions as described above |
| 2 | Invalid configuration, missing dependency, invalid metadata, empty selection or all variants skipped |

## Execution model

The default [C11 host](../tests/test262_host.c) creates a fresh process and
VM per variant, installs `xjs_install_stdlib` and uses an 8 MiB XJS allocator
limit. The process, compiler scratch space and JIT code pages have separate
costs. The timeout applies per subprocess. The default is five seconds with
up to four workers. `--no-jit` calls `xjs_set_jit_enabled(vm, false)`.
Installing an interrupt handler keeps native dispatch available.

- The runner reads [Test262 frontmatter](https://github.com/tc39/test262/blob/3bdf15a6e251c469fea90cc613486b84272785a7/INTERPRETING.md).
  Normal scripts run in both modes. `noStrict` and `onlyStrict` select one.
  Strict scripts get a leading strict directive. Raw tests keep their exact
  bytes and load no harness files. A raw module still uses the module loader.
- Each helper runs as a separate global script on the same VM, in order from
  `assert.js` to `sta.js`, then `doneprintHandle.js` for async tests and the
  listed includes. The host supplies `print`, `$262.global`, `$262.gc`,
  `$262.detachArrayBuffer` and `$262.evalScript`. The last one runs a new
  global script in the same VM. Its `var` declarations follow script rules
  even when the caller uses strict mode. After the host drains microtasks,
  the runner checks for exactly one async completion marker and no failure marker
  on tests flagged `async`.
- The host runs `CanBlockIsFalse` tests. `Atomics.waitAsync` supports
  notifications and deadlines within a single VM. The host drains ready
  jobs and provides no background agents or blocking waits. Embedders
  can use `xjs_next_wait_ms` to schedule another drain for a finite timeout.
- Modules run from their original paths through a [test-only bridge](../tests/test262_module.c)
  to the [CLI loader](../src/core/module_loader.c). Files with `_FIXTURE` in their
  names are dependencies. They are excluded from the standalone test count.
  The C API's `xjs_eval` remains a script entry point.
- Parse and resolution negatives compile without running the test body.
  Missing or ambiguous exports and syntax errors in dependencies are reported
  during resolution. A missing file, compiler limit, OOM or harness failure
  cannot satisfy a syntax negative. Runtime negatives check the exception's
  constructor against the corresponding global constructor.
- Tests requiring unavailable host operations are skipped. Unsupported JS
  features are still attempted. The runner detects host requirements from
  flags, helper names and direct `$262` references. This is a conservative
  filter and can include a reference in a comment.

### Supplemental CLI and bytecode runs

Use the [RegExp-enabled executables](../README.md#enabling-regexp) to reproduce
the supplemental measurements below. A full smoke run uses the default
selection with each executable.

```bash
python3 -B tests/run_test262.py --engine cli --build build/with-regexp
python3 -B tests/run_test262.py --engine cli --build build/with-regexp --no-jit
python3 -B tests/run_test262.py --engine rt --build build/with-regexp
```

`--engine cli` runs `xjs`. `--engine rt` compiles with `xjs` and executes with
the interpreter-only `xjs-rt`. For compile-time negatives both use the compiler
alone. The standalone tools combine helper and test sources, auto-detect
modules and expose fewer built-ins. They stage sibling fixtures in a temporary
directory. They cannot inspect exception constructors, so runtime negatives
are skipped. Use the default host for the primary measurement.

## Current results

On 2026-12-30 the default C11 interpreter ran the pinned suite on Apple
M4, macOS 27.2.1 with Apple Clang 21 at `-O3`, QuickJS support sources dated
2026-06-04 and an 8 MiB VM allocator limit. The comparison used five workers
and a ten-second timeout per process. The C host passed **84,822 of 96,234
executed variants (88.14%)**. This includes 14 allocation failures in the
denominator and excludes 7,736 skips.

The initial C11 port matched all 103,970 pre-migration statuses. Follow-up
work on `super()`, lexical `this` and constructor returns fixed **90 variants
in 45 files**. Every former pass still passed. All selected variants
passed in 44,052 of 54,111 files. The
default host and CLI report `jit=none` via `--build-info`. The runner
records this as `"jit": false` even without an explicit `--no-jit`.

| Area | Variants | Passed | Failed | OOM | Skipped |
|---|---:|---:|---:|---:|---:|
| `language` | 45,015 | 43,753 | 1,229 | 0 | 33 |
| `built-ins` | 47,703 | 37,608 | 9,516 | 0 | 579 |
| `annexB` | 1,353 | 921 | 348 | 0 | 84 |
| `staging` | 2,791 | 2,308 | 305 | 14 | 164 |
| `harness` | 236 | 232 | 0 | 0 | 4 |
| `intl402` | 6,872 | 0 | 0 | 0 | 6,872 |
| **Total** | **103,970** | **84,822** | **11,398** | **14** | **7,736** |

Compared with [XJS `5391aa4`](https://github.com/shezw/xjs/commit/5391aa452fc81cc92a9785264b4a2832deb5c3ad),
the pre-migration interpreter had gained 16 files in both strict and sloppy mode.
Closing captures at the
end of their lexical scopes accounts for 14 of those files (28 variants),
including blocks, `for` heads, `switch` arms and `catch` parameters. The
prototype cache accounts for the other two. In `staging/sm/extensions/regress-480579.js` and `regress-481516.js`,
a property added to the intermediate prototype shadows a cached value.
No previous passes were lost.

Compared with [`31009dd`](#measured-baseline), all 47,126 prior passes
remain. The 37,696 additional passes include 36,947 former failures, 79
allocation failures, 30 compiler limits and 640 previously skipped cases.
The host now runs 636 more buffer detachment variants and four
`CanBlockIsFalse` variants. Both runs finished without crashes, timeouts,
compiler limits, harness failures or runner errors.

### Remaining failures and skips

- The 11,398 failures include 10,813 at runtime, 489 during parsing, 86 in
  async completion and 10 during module resolution. The largest group is
  `built-ins/Temporal` with 9,256 failures. Other gaps include class
  declarations and expressions, `super`, direct `eval`, Annex B block
  functions, `ShadowRealm` and deferred imports.
- Negative tests passed in 8,807 of 8,965 parse cases, 33 of 34 resolution
  cases and 51 of 66 runtime cases. These are subsets of the totals above.
- All 14 allocation failures come from seven `staging/sm` files in two
  modes. They exercise large JSON arrays, Unicode strings and patterns,
  string replacement, deep weak maps and other large allocations.
- The runner skipped 6,872 ECMA-402 variants, 529 requiring `createRealm`,
  224 requiring agents, 84 requiring `IsHTMLDDA`, 14 requiring blocking
  waits and 13 requiring `AbstractModuleSource`.

### Smoke results by execution environment

The C11 interpreter passed the host suite on M4 and RK3506J. The board
ran a native ARMv7 build with `pointer_bits=32 jit=none`. The JIT rows
below are historical results from before the C11 migration.

| 64 files, 116 variants | Passed | Failed | Skipped |
|---|---:|---:|---:|
| C host with standard library, ARM64 JIT | 116 | 0 | 0 |
| C host with standard library, M4 interpreter | 116 | 0 | 0 |
| C host with standard library, RK3506J ARM32 JIT | 116 | 0 | 0 |
| C host with standard library, RK3506J interpreter | 116 | 0 | 0 |
| CLI with RegExp, ARM64 JIT | 62 | 41 | 13 |
| CLI with RegExp, interpreter | 62 | 41 | 13 |
| Standalone runtime with RegExp | 62 | 41 | 13 |

The standalone runs skip six buffer detachment cases, two nonblocking
agent cases, two `$262.evalScript` cases and three runtime negatives.
These runs and the local regression suites are separate from the full
C host totals.

## Measured baseline

On 2026-12-28, [XJS `31009dd`](https://github.com/shezw/xjs/commit/31009ddd43e25f538f1112643e7579095adc352e)
ran TC39 `3bdf15a6e251c469fea90cc613486b84272785a7` on an Apple M4 with
Apple Clang 21, `-O3`, QuickJS sources dated 2026-06-04, Python 3.9.6 and
PyYAML 6.0.3. Each full run used four workers and five seconds per variant.

| C host, either mode | Variants | Passed | Failed | OOM | Compiler limit | Skipped |
|---|---:|---:|---:|---:|---:|---:|
| `language` | 45,015 | 27,747 | 17,205 | 0 | 30 | 33 |
| `built-ins` | 47,703 | 17,758 | 28,708 | 76 | 0 | 1,161 |
| `annexB` | 1,353 | 471 | 798 | 0 | 0 | 84 |
| `staging` | 2,791 | 922 | 1,634 | 17 | 0 | 218 |
| `harness` | 236 | 228 | 0 | 0 | 0 | 8 |
| `intl402` | 6,872 | 0 | 0 | 0 | 0 | 6,872 |
| **Total** | **103,970** | **47,126** | **48,345** | **93** | **30** | **8,376** |

The default ARM64 JIT configuration and `--no-jit` produced identical
statuses, phases and diagnostics for every `(path, mode)` pair. The table
reports one run. Without a baseline, these results give exit status 1.
The [dispatch optimization](arm64-hot-paths.md#dispatch-after-nested-compilation)
preserved every result from [`2a5c2d6`](https://github.com/shezw/xjs/commit/2a5c2d6106826c380d349d2ea27fe9fd32c10d1f).
Both `--baseline` comparisons returned status 0.

Of 54,111 test files, all selected variants passed for 24,767 files.
The variant pass fraction was **47,126 / 95,594 (49.30%)** among executed
variants. The denominator includes resource failures and excludes skips.
There were zero crashes, timeouts, harness failures or runner errors.

The 48,345 failures were classified as 39,132 runtime, 6,492 parse, 2,670
async completion and 51 resolution failures. Of the negative tests, 7,421
of 8,965 parse variants, 33 of 34 resolution variants and 42 of 66 runtime
variants produced the expected failure. These are subsets of the totals above.

The skip counts were 6,872 for ECMA-402, 664 for buffer detachment, 501 for
new realms, 224 for agents, 84 for IsHTMLDDA, 18 for CanBlock and 13 for
AbstractModuleSource. The 30 compiler limits involved large lists of private
class members. The 93 OOM results include large arrays, Promise combinators
and staging tests. The full run retains both kinds of resource failures.

| Original 44-file smoke set at `31009dd` | Passed | Failed | Skipped |
|---|---:|---:|---:|
| C host with standard library, JIT enabled | 77 | 0 | 0 |
| C host with standard library, interpreter | 77 | 0 | 0 |
| CLI with RegExp, JIT enabled | 45 | 27 | 5 |
| CLI with RegExp, interpreter | 45 | 27 | 5 |
| Standalone runtime with RegExp | 45 | 27 | 5 |

The [local script](../tests/semantics.py), [RegExp](../tests/regexp.py) and
[module](../tests/modules.py) suites remain separate from these totals.
