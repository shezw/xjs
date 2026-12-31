# XJS Engine
# tests/test262_runner_test.py    2026-12-28
#  ______     __  __     ______     ______     __     __
# /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
# \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
#  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
#   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
#
# @link    : https://github.com/shezw/xjs
# @author  : shezw
# @email   : hello@shezw.com

"""Exercise the Test262 runner independently of changes in the upstream corpus."""

import argparse
from contextlib import redirect_stdout
from dataclasses import replace
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

import run_test262 as runner

BUILD = Path(os.environ.get("XJS_BUILD_DIR", "build"))
SCRIPT = Path(runner.__file__).resolve()
SAMPLE = runner.Case("a.js", "sloppy", (), False, "", "")


class RunnerTests(unittest.TestCase):
    def test_variants_and_include_order(self):
        self.assertEqual(runner.modes(set()), ("sloppy", "strict"))
        for flag, mode in [("onlyStrict", "strict"), ("noStrict", "sloppy"),
                           ("raw", "raw"), ("module", "module")]:
            self.assertEqual(runner.modes({flag}), (mode,))
        self.assertEqual(runner.modes({"raw", "module"}), ("module",))
        self.assertEqual(runner.includes({}, {"raw", "module"}), ())
        self.assertEqual(runner.includes({"includes": ["z.js", "a.js"]}, {"async"}),
                         ("assert.js", "sta.js", "doneprintHandle.js", "z.js", "a.js"))
        with self.assertRaises(ValueError):
            runner.modes({"onlyStrict", "noStrict"})
        with self.assertRaises(ValueError):
            runner.includes({"includes": ["../a.js"]}, set())

    def test_matching_failure_phase_and_type(self):
        parse = replace(SAMPLE, phase="parse", error="SyntaxError")
        link = replace(parse, mode="module", phase="resolution")
        runtime = replace(SAMPLE, phase="runtime", error="TypeError")
        for case, status, diagnostic in [(parse, 1, "bad syntax"), (link, 6, "missing export"),
                                         (runtime, 2, "Uncaught TypeError: wrong type")]:
            self.assertEqual(runner.verdict(case, status, "", diagnostic).status, "pass")
            self.assertEqual(runner.verdict(case, 0, "", "").status, "fail")
        for case, status, diagnostic in [(parse, 6, "missing export"), (link, 1, "bad syntax"),
                                         (parse, 2, "Uncaught SyntaxError"),
                                         (runtime, 2, "Uncaught TypeErrorX"),
                                         (runtime, 2, "Uncaught <thrown>: TypeError"),
                                         (parse, 1, "cannot open module: missing.js")]:
            self.assertEqual(runner.verdict(case, status, "", diagnostic).status, "fail")

    def test_infrastructure_failures(self):
        case = replace(SAMPLE, phase="parse", error="SyntaxError")
        for code, result in [(-6, "crash"), (3, "oom"), (4, "error"), (5, "error"),
                             (7, "harness"), (13, "fail"), (1, "limit")]:
            self.assertEqual(runner.verdict(case, code, "", "too many registers").status, result)
        with patch.object(runner, "invoke", side_effect=subprocess.TimeoutExpired("xjs", 1)):
            options = argparse.Namespace(engine="host", timeout=1, build=BUILD, no_jit=False, suite=BUILD)
            self.assertEqual(runner.run(case, options).status, "timeout")

    def test_async_protocol(self):
        case = replace(SAMPLE, async_test=True)
        ok = "Test262:AsyncTestComplete\n"
        error = "Test262:AsyncTestFailure:TypeError\n"
        self.assertEqual(runner.verdict(case, 0, ok, "").status, "pass")
        for output in ("", error, ok + ok, ok + error, error + ok, ok.rstrip() + "!"):
            self.assertEqual(runner.verdict(case, 0, output, "").status, "fail")
        self.assertEqual(runner.verdict(case, 2, ok, "Uncaught Error").status, "fail")

    def test_baseline(self):
        self.assertTrue(runner.regression("pass", "skip"))
        self.assertTrue(runner.regression("pass", "fail"))
        self.assertTrue(runner.regression("fail", "oom"))
        self.assertTrue(runner.regression("crash", "crash"))
        self.assertFalse(runner.regression("fail", "pass"))
        self.assertFalse(runner.regression("fail", "fail"))
        profile = {"test262": "abcd", "engine": "host", "jit": False}
        row = {"path": SAMPLE.path, "mode": SAMPLE.mode, "status": "pass"}
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "baseline.json"
            path.write_text(json.dumps({**profile, "results": [row]}))
            self.assertEqual(runner.baseline_status(path, profile, [SAMPLE]), {("a.js", "sloppy"): "pass"})
            for key, value in (("test262", "old"), ("engine", "cli"), ("jit", True)):
                with self.assertRaises(ValueError):
                    runner.baseline_status(path, {**profile, key: value}, [SAMPLE])
            with self.assertRaises(ValueError):
                runner.baseline_status(path, profile, [replace(SAMPLE, mode="strict")])


class HostTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.suite = Path(temp.name) / "suite"
        self.test = self.suite / "test"
        self.test.mkdir(parents=True)
        self.report = self.suite.parent / "results.json"
        helpers = self.suite / "harness"
        helpers.mkdir()
        (helpers / "assert.js").write_text("var order = 'A';")
        (helpers / "sta.js").write_text("order += 'B';")
        (helpers / "more.js").write_text("order += 'C';")
        (helpers / "broken.js").write_text("throw new TypeError();")
        (helpers / "doneprintHandle.js").write_text(
            "function $DONE(){ print('Test262:AsyncTestComplete'); }")

    def add(self, file, flags="", code="", extra=""):
        (self.test / file).write_text(f"/*---\nflags: [{flags}]\n{extra}\n---*/\n{code}\n")

    def check_results(self, expected, exit_code, *args):
        cmd = [sys.executable, "-B", SCRIPT, "--build", BUILD, "--suite", self.suite,
               "--all", "--report", self.report, *args]
        result = subprocess.run(cmd, capture_output=True, text=True, timeout=20)
        self.assertEqual(result.returncode, exit_code, result.stdout + result.stderr)
        if expected is None:
            return
        data = json.loads(self.report.read_text())
        self.assertEqual(data["counts"], expected, data["results"])
        return data["results"]

    def test_script_and_module_goals(self):
        self.add("script.js", code="if (order !== 'ABC') throw 1;", extra="includes: [more.js]")
        self.add("async.js", "async, onlyStrict", "Promise.resolve().then($DONE);")
        self.add("raw.js", "raw", "if (typeof order !== 'undefined') throw 2;")
        self.add("raw-module.js", "module, raw", "if (typeof order !== 'undefined') throw 3; export {}")
        (self.test / "data_FIXTURE.js").write_text("export const v = 5;")
        self.add("module.js", "module", "import {v} from './data_FIXTURE.js'; if (v!==5) throw 4;")
        self.add("parse.js", "onlyStrict", "const c;", "negative: {phase: parse, type: SyntaxError}")
        self.add("link.js", "module", "import {y} from './data_FIXTURE.js';",
                 "negative: {phase: resolution, type: SyntaxError}")
        self.add("runtime.js", "noStrict", "throw new TypeError('expected');",
                 "negative: {phase: runtime, type: TypeError}")
        self.check_results({"pass": 9}, 0)
        rows = self.check_results({"pass": 9}, 0, "--no-jit")
        self.assertFalse(any("_FIXTURE" in r["path"] for r in rows))

    def test_eval_script(self):
        self.add("script.js", code="""
            if ($262.evalScript("var fromScript = 4; fromScript + 3") !== 7) throw 1;
            if (Object.getOwnPropertyDescriptor(globalThis, 'fromScript').configurable) throw 2;
            if ($262.evalScript("fromScript += 1") !== 5 || fromScript !== 5) throw 3;
            (0, eval)("var fromEval = 6");
            if (!Object.getOwnPropertyDescriptor(globalThis, 'fromEval').configurable) throw 4;
        """)
        self.add("syntax.js", "noStrict", "$262.evalScript('const invalid;')",
                 "negative: {phase: runtime, type: SyntaxError}")
        self.add("runtime.js", "onlyStrict", "$262.evalScript('throw new TypeError()')",
                 "negative: {phase: runtime, type: TypeError}")
        for args in ((), ("--no-jit",)):
            self.check_results({"pass": 4}, 0, *args)

    def test_file_imports(self):
        (self.test / "data_FIXTURE.js").write_text(
            "export let n=1;export function inc(){n++;}")
        self.add("computed.js", "async", """
            const path='./data_FIXTURE.js';
            Promise.all([import(path),import('././data_FIXTURE.js')]).then(([a,b])=>{
                a.inc();
                if (a!==b || b.n!==2 || Reflect.set(b,'n',3)) throw 1;
                $DONE();
            });
        """)
        self.add("eval.js", "async", """
            eval("import('./data_FIXTURE.js')").then(m=>{if(m.n===1) $DONE();});
        """)
        self.add("namespace.js", "module", """
            import * as ns from './data_FIXTURE.js';
            if (Object.getPrototypeOf(ns)!==null ||
                Object.prototype.toString.call(ns)!=='[object Module]') throw 1;
            if (Reflect.set(ns,'n',2) || Reflect.set(ns,'missing',1)) throw 2;
            if (!Reflect.defineProperty(ns,'n',{value:1})) throw 3;
        """)
        self.add("missing.js", "async", """
            import('./absent.js').catch(e=>{if(e instanceof TypeError) $DONE();});
        """)
        self.add("not-a-module.js", "noStrict", "import './data_FIXTURE.js';",
                 "negative: {phase: parse, type: SyntaxError}")
        for args in ((), ("--no-jit",)):
            self.check_results({"pass": 8}, 0, *args)

    def test_false_positives(self):
        wrong = "negative: {phase: runtime, type: TypeError}"
        self.add("string.js", "noStrict", "throw 'TypeError';", wrong)
        self.add("name.js", "noStrict", "throw {name:'TypeError'};", wrong)
        self.add("helper.js", "noStrict", "", wrong + "\nincludes: [broken.js]")
        self.add("unexecuted.js", "noStrict", "throw new SyntaxError();",
                 "negative: {phase: parse, type: SyntaxError}")
        self.add("missing.js", "async, noStrict")
        self.add("twice.js", "async, noStrict", "$DONE(); $DONE();")
        self.check_results({"fail": 5, "harness": 1}, 1)

    def test_regression_despite_equal_counts(self):
        self.add("fixed.js", "noStrict", "1;")
        self.add("broken.js", "noStrict", "throw new Error('regression');")
        baseline = self.report.with_name("before.json")
        baseline.write_text(json.dumps({
            "test262": "fixture", "engine": "host", "jit": False,
            "results": [
                {"path": "broken.js", "mode": "sloppy", "status": "pass"},
                {"path": "fixed.js", "mode": "sloppy", "status": "fail"},
            ],
        }))
        argv = [str(SCRIPT), "--build", str(BUILD), "--suite", str(self.suite), "--all",
                "--no-jit", "--baseline", str(baseline), "--report", str(self.report)]
        with patch.object(runner, "revision", return_value="fixture"), patch.object(sys, "argv", argv):
            with redirect_stdout(io.StringIO()):
                self.assertEqual(runner.main(), 1)
        after = json.loads(self.report.read_text())
        self.assertEqual(after["counts"], {"pass": 1, "fail": 1})
        self.assertEqual((after["regressions"], after["new_passes"]), (1, 1))

    def test_nonblocking_agent(self):
        self.add("blocked.js", "onlyStrict, CanBlockIsTrue", "throw new Error();")
        self.add("nonblocking.js", "onlyStrict, CanBlockIsFalse",
                 "Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 0);",
                 "negative:\n  phase: runtime\n  type: TypeError")
        self.check_results({"pass": 1, "skip": 1}, 0)

    def test_detach_buffer(self):
        (self.suite / "harness" / "detachArrayBuffer.js").write_text(
            "function detach(a) { $262.detachArrayBuffer(a); }")
        self.add("detach.js", "", """
            const bytes = new Uint8Array([1, 2]), buf = bytes.buffer;
            detach(buf);
            if (bytes[0] !== undefined || bytes.byteLength || buf.byteLength || !buf.detached)
                throw new Error("stale view");
        """, "includes: [detachArrayBuffer.js]")
        self.add("bad.js", "noStrict", "$262.detachArrayBuffer(new Uint8Array(1))",
                 "negative:\n  phase: runtime\n  type: TypeError")
        self.check_results({"pass": 3}, 0)
        self.assertEqual(runner.skip_reason("case.js", set(), ["detachArrayBuffer.js"],
                                            b"", "", "cli"), "$262.detachArrayBuffer")

    def test_selection(self):
        self.add("a.js", "onlyStrict", extra="features: [one]")
        self.add("b.js", "noStrict", extra="features: [two]")
        self.add("c.js", "noStrict", "$262.createRealm();")
        rows = self.check_results({"pass": 1, "skip": 1}, 0, "--shard", "1/2")
        self.assertEqual([r["path"] for r in rows], ["a.js", "c.js"])
        self.check_results({"pass": 1}, 0, "--feature", "one", "--mode", "strict")
        self.check_results(None, 2, "--feature", "unknown")
        self.check_results(None, 2, "--shard", "0/2")
        self.check_results({"skip": 1}, 2, "--shard", "3/3")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--build", type=Path, default=BUILD)
    options, rest = parser.parse_known_args()
    BUILD = options.build.resolve()
    unittest.main(argv=[sys.argv[0], *rest])
