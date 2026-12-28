<!--
    XJS Engine
    docs/test262.md    2026-12-28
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

From the XJS root, use the [CX toolchain and QuickJS sources](../README.md#building-and-verifying),
Python 3.9 or newer, and PyYAML. The C host needs the sources in
`bench/quickjs` for RegExp, Unicode and number conversion. The QuickJS CLI
and Node are only needed by the separate cross-engine tests.

```bash
git submodule update --init --depth 1 -- tests/test262
python3 -m pip install PyYAML
bash tests/build_test262.sh
python3 -B tests/test262_runner_test.py
python3 -B tests/run_test262.py --report build/smoke.json
python3 -B tests/run_test262.py --no-jit
```

The [build script](../tests/build_test262.sh) accepts an output directory
(default `build`), `CXC` (default `../../cxc/build/cxc2`) and `CC` (default
`clang`). Use the same directory with `--build DIR` on both Python commands.
The [runner checks](../tests/test262_runner_test.py) include synthetic failures
to verify that a wrong error type, a wrong phase, a failing helper or duplicate
async completion cannot pass. They also check that an equal number of fixes
and regressions produces a failing comparison.

With no paths or feature filters, the [runner](../tests/run_test262.py) selects
[44 files](../tests/test262-smoke.txt) with 77 variants. The smoke set exercises
the harness, UTF-16, BigInt, JSON, DataView, RegExp, bindings, private fields,
generators, promises, module dependencies and top-level await. It also includes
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
python3 -B tests/run_test262.py --all --jobs 4 --timeout 5 --report build/all.json
python3 -B tests/run_test262.py --all --jobs 4 --timeout 5 --no-jit --report build/interpreter.json
```

The two full runs currently exit with status 1. Each JSON file records the
suite revision, requested engine and JIT setting, command, counts, skip reasons
and one result per `(path, mode)`. Re-run the reported path with its `--mode`
and the same engine. Use `--verbose` for all outcomes. Otherwise the console
shows up to twelve failures plus progress and totals.

To compare a change, keep an earlier report, rebuild and repeat the same
selection. For example, after producing `build/all.json` as above, run

```bash
bash tests/build_test262.sh
python3 -B tests/run_test262.py --all --baseline build/all.json --report build/after.json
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
up to four workers. `--no-jit` disables JIT dispatch via the interrupt hook.

- The runner reads [Test262 frontmatter](https://github.com/tc39/test262/blob/3bdf15a6e251c469fea90cc613486b84272785a7/INTERPRETING.md).
  Normal scripts run in both modes. `noStrict` and `onlyStrict` select one.
  Strict scripts get a leading strict directive. Raw tests keep their exact
  bytes and load no harness files. A raw module still uses the module loader.
- Each helper runs as a separate global script on the same VM, in order from
  `assert.js` to `sta.js`, then `doneprintHandle.js` for async tests and the
  listed includes. The host supplies `print`, `$262.global`, `$262.gc` and
  `$262.evalScript`. It drains the microtask queue. An async test must print
  exactly one completion marker with no failure marker.
- Modules run from their original paths through a [test-only bridge](../tests/test262_module.cx)
  to the [CLI loader](../src/module_loader.cx). Files with `_FIXTURE` in their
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
the supplemental measurements below.

```bash
for engine in cli rt; do
    python3 -B tests/run_test262.py --engine "$engine" --build build/with-regexp \
        built-ins/JSON/parse/text-negative-zero.js built-ins/BigInt/asIntN/arithmetic.js \
        language/module-code/instn-named-bndng-const.js \
        language/module-code/ambiguous-export-bindings/error-import-named.js \
        language/module-code/instn-resolve-err-syntax-1.js
done
```

`--engine cli` runs `xjs`. `--engine rt` compiles with `xjs` and executes with
the interpreter-only `xjs-rt`. For compile-time negatives both use the compiler
alone. The standalone tools combine helper and test sources, auto-detect
modules and expose fewer built-ins. They stage sibling fixtures in a temporary
directory. They cannot inspect exception constructors, so runtime negatives
are skipped. Use the default host for the primary measurement.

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

| Same 44-file smoke set | Passed | Failed | Skipped |
|---|---:|---:|---:|
| C host with standard library, JIT enabled | 77 | 0 | 0 |
| C host with standard library, interpreter | 77 | 0 | 0 |
| CLI with RegExp, JIT enabled | 45 | 27 | 5 |
| CLI with RegExp, interpreter | 45 | 27 | 5 |
| Standalone runtime with RegExp | 45 | 27 | 5 |

The [local script](../tests/semantics.py), [RegExp](../tests/regexp.py) and
[module](../tests/modules.py) suites remain separate from these totals.
