# XJS Engine
# tests/modules.py    2026-12-28
#  ______     __  __     ______     ______     __     __
# /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
# \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
#  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
#   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
#
# @link    : https://github.com/shezw/xjs
# @author  : shezw
# @email   : hello@shezw.com


"""Exercise ES module graphs as source and as source-independent bytecode."""

import argparse
import subprocess
import tempfile
from pathlib import Path


FILES = {
    "named.mjs": r"""
        export let n=1;
        export {n as "2", n as "10", n as "a\"b", n as "😀", n as "\ue000"};
        export function step(){ n++; }
    """,
    "renamed.mjs": r"""export { "a\"b" as "x-y" } from "./named.mjs";""",
    "broken.mjs": "export const bad=;",
    "truncated.mjs": "export const bad={",
    "broken-link.mjs": "import './effect.mjs';import {bad} from './counter.mjs';",
    "cycle-root.mjs": "import './cycle-leaf.mjs'; await 1; throw new Error('cycle');",
    "cycle-leaf.mjs": "import './cycle-root.mjs'; await 1; export const ok=1;",
    "nested/entry.mjs": "export function load(){return import('../counter.mjs');}",
    "data.json": r"""{"a":"\u4e2d","nested":[3,4],"__proto__":5}""",
    "bad.json": """{"a":}""",
    "data.txt": "hello\n'quote' \"backslash\" \\ 😀",
    "series.mjs": """
        export function* values(n) {
            try { yield* [n,n+1]; } finally { console.log('closed'); }
        }
        export async function* stream(n) {
            for (const x of values(n)) yield await Promise.resolve(x);
        }
    """,
    "counter.mjs": """
        export let value=1, alt=2;
        export const inc=()=>{value++;alt+=2;};
        export function receiver(){return this===undefined;}
        export {value as default, value as both};
        export class C {#v=2; get(){return this.#v+value;}}
        export const holder={a:1};
        export const get=()=>value;
    """,
    "relay.mjs": """
        export {default,value as counter,alt as other,inc} from './counter.mjs';
        export * as ns from './counter.mjs';
    """,
    "forward.mjs": """
        import d,{inc,value as x,alt} from "./counter.mjs";
        export {d as default,inc,x,alt};
    """,
    "a.mjs": "export * from './counter.mjs'; export const a=1;",
    "b.mjs": "export * from './counter.mjs'; export const b=2;",
    "both.mjs": "export * from './a.mjs'; export * from './b.mjs';",
    "collision.mjs": "export const value=99;",
    "ambig.mjs": "export * from './counter.mjs'; export * from './collision.mjs';",
    "prefer.mjs": """
        export * from './counter.mjs'; export * from './collision.mjs';
        export {value} from './collision.mjs';
    """,
    "cycle-a.mjs": """
        import {getB} from './cycle-b.mjs';
        export function getA(){return 'a';}
        export function read(){return getB();}
    """,
    "cycle-b.mjs": """
        import {getA} from './cycle-a.mjs';
        export function getB(){return getA()+'b';}
        console.log(getA());
    """,
    "tdz-a.mjs": "import './tdz-b.mjs'; export let v=3;",
    "tdz-b.mjs": "import {v} from './tdz-a.mjs'; try{console.log(v);}catch(e){console.log(e.name);}",
    "star-a.mjs": "export * from './star-b.mjs'; export let a=1;",
    "star-b.mjs": "export * from './star-a.mjs'; export let b=2;",
    "order1.mjs": "console.log('a1');await 1;console.log('a2');export const v=1;",
    "order2.mjs": "console.log('b1');await 2;console.log('b2');export const v=2;",
    "effect.mjs": "console.log('effect');export let value=1;export function inc(){value++;}",
    "throws.mjs": "console.log('start');throw 'fail';",
    "reject.mjs": "await Promise.reject('module-failed');console.log('lost');export const v=1;",
    "pending.mjs": "await new Promise(()=>{});console.log('lost');",
    "async.mjs": "export const v=await Promise.resolve(4).then(x=>x+1);",
    "mutate.mjs": """
        export let v=1;
        export const read=()=>v;
        export function bump(){v++;}
        await Promise.resolve().then(bump);
        v+=3;
    """,
    "sub/one.mjs": "import {value,inc} from '../counter.mjs'; inc();export {value};",
    "meta.mjs": "export const me=import.meta; export function grab(){return import.meta;}",
    "def1.mjs": "export default function(a){return a+1;}",
    "def2.mjs": "export default class { v=3; get(){return this.v;} }",
    "def3.mjs": "let z=2;export default z;z+=3;export {z};",
    "def4.mjs": "export default async function fun(){return 4;} export {fun};",
    "pattern.mjs": "export const {a,b:c}={a:1,b:2};export let [x,y]=[3,4];",
    "sync.mjs": """
        export async function read(){await 1;return 1;}
        console.log('dep');
        Promise.resolve().then(()=>console.log('queued'));
    """,
}

# A collection at the leaf exercises every active frame, including the
# compiler-generated waits in the 62 intermediate dependencies.
for level in range(63):
    if level == 0:
        source = "for(let j=0;j<10000;j++){const z={j};}export const x=await Promise.resolve(1);"
    else:
        source = f"import {{x as prev}} from './level{level-1}.mjs';export const x=prev+1;"
    FILES[f"level{level}.mjs"] = source

# Overlapping diamonds share the same two live bindings. A linker that
# explores every path instead of each (module, name) pair scales poorly.
FILES["star29.mjs"] = "export let n=1;export function inc(){n++;}"
FILES["star28.mjs"] = "export * from './star29.mjs';"
for level in range(28):
    FILES[f"star{level}.mjs"] = (
        f"export * from './star{level+1}.mjs';export * from './star{level+2}.mjs';"
    )

SYNTAX, REJECT, PENDING = "<syntax>", "<rejected>", "<pending>"
CASES = {
    "namespace-descriptor": ("""
        import * as ns from './counter.mjs';
        const before=Object.getOwnPropertyDescriptor(ns,'value');
        ns.inc();
        console.log(before.value,before.writable,before.enumerable,before.configurable,
                    Object.getOwnPropertyDescriptor(ns,'value').value);
        console.log(Reflect.defineProperty(ns,'value',{value:2}),
                    Reflect.defineProperty(ns,'value',{writable:false}),Object.isFrozen(ns));
        console.log(Object.isExtensible(ns),ns[Symbol.toStringTag]);
    """, "1 true true false 2\ntrue false false\nfalse Module"),
    "namespace-names": (r"""
        import * as ns from './named.mjs';
        import { "x-y" as v } from './renamed.mjs';
        ns.step();
        console.log(Object.keys(ns).join(','),ns['a"b'],ns[10],v);
    """, '10,2,a"b,n,step,😀,\ue000 2 2 2'),
    "dynamic-bad-dependency": ("""
        try { await import('./broken.mjs'); } catch(e) { console.log(e.name); }
        try { await import('./truncated.mjs'); } catch(e) { console.log(e.name); }
        try { await import('./broken-link.mjs'); } catch(e) { console.log(e.name); }
        console.log((await import('./counter.mjs')).value);
    """, "SyntaxError\nSyntaxError\nSyntaxError\n1"),
    "dynamic-cycle-error": ("""
        let err;
        try { await import('./cycle-root.mjs'); } catch(e) { err=e; }
        try { await import('./cycle-leaf.mjs'); } catch(e) { console.log(e===err,e.message); }
    """, "true cycle"),
    "dynamic-relative": ("""
        import * as ns from './counter.mjs';
        const outer=await import('./nested/entry.mjs');
        const alias=await outer.load();
        alias.inc();
        console.log(ns===alias,ns.value);
    """, "true 2"),
    "dynamic-computed": ("""
        const base='./coun';
        try {
            const a=await import(base+'ter.mjs'), b=await import('././'+base+'ter.mjs');
            a.inc();console.log(a===b,b.value);
        } catch(e) { console.log(e.name); }
    """, "true 2"),
    "dynamic-known": ("""
        import * as ns from './counter.mjs';
        const path='./counter.mjs';
        console.log((await import(path))===ns);
    """, "true"),
    "dynamic-order": ("""
        let log='';
        const p=import({toString(){log+='s';return './counter.mjs';}},
                       {get with(){log+='w';return {type:1};}});
        console.log(log);
        try {await p;} catch(e) {console.log(e.name);}
    """, "sw\nTypeError"),
    "script-import": ("""
        var await=3;
        function read(){return import('./counter.mjs');}
        read().then(ns=>console.log(await,ns.value));
        console.log('first');
    """, "first\n3 1"),
    "script-strict": ("""
        'use strict';
        import('./counter.mjs').then(ns=>console.log(ns.value));
        try {missing=3;} catch(e) {console.log(e.name);}
    """, "ReferenceError\n1"),
    "resource-json": ("""
        import a from './data.json' with {type:'json'};
        const b=await import('./data.json',{with:{type:'json'}});
        console.log(a===b.default,a.a,a.nested[1],a.__proto__);
    """, "true 中 4 5"),
    "resource-text": (r"""
        import a from './data.txt' with { type: "text" };
        const b=await import('./data.txt',{with:{type:'text'}});
        console.log(a===b.default,JSON.stringify(a));
    """, r'''true "hello\n'quote' \"backslash\" \\ 😀\n"'''),
    "resource-invalid": ("import './effect.mjs';import './bad.json' with {type:'json'};", SYNTAX),
    "resource-duplicate": ("import './data.json' with {type:'json', 'type':'json'};", SYNTAX),
    "dynamic-spread": ("import(...['./counter.mjs']);", SYNTAX),
    "dynamic-extra": ("import('./counter.mjs',{},0);", SYNTAX),
    "control-import": ("if (true) import './counter.mjs';", SYNTAX),
    "control-export": ("if (true) export var x=1;", SYNTAX),
    "strict-name": ("var public;", SYNTAX),
    "generator-export": ("""
        import {values} from './series.mjs';
        for (const n of values(7)) { console.log(n); break; }
        console.log('end');
    """, "7\nclosed\nend"),
    "generator-await": ("""
        import {stream} from './series.mjs';
        const out=[];
        for await (const n of stream(3)) { out.push(n); }
        console.log(out.join());
    """, "closed\n3,4"),
    "generator-close": ("""
        import {stream} from './series.mjs';
        for await (const n of stream(5)) { console.log(n); break; }
        console.log('end');
    """, "5\nclosed\nend"),
    "live": ("""
        import d,{value as n,inc,alt,get} from './counter.mjs';
        const read=()=>n;
        console.log(d,n,alt,get(),read());
        inc();
        console.log(d,n,alt,get(),read());
    """, "1 1 2 1 1\n2 2 4 2 2"),
    "namespace": ("""
        import * as ns from './counter.mjs';
        console.log(Object.keys(ns).join(','));
        ns.inc();
        console.log(ns.default,ns.value,Object.hasOwn(ns,'value'),'alt' in ns);
    """, "C,alt,both,default,get,holder,inc,receiver,value\n2 2 true true"),
    "namespace-write": ("""
        import * as ns from './counter.mjs';
        for (const f of [()=>ns.value=9,()=>ns.unknown=8,()=>delete ns.value]){
            try{f();console.log('bad');}catch(e){console.log(e.name);}
        }
        console.log(ns.value);
    """, "TypeError\nTypeError\nTypeError\n1"),
    "binding-write": ("""
        import {value,holder} from './counter.mjs';
        try{value=9;}catch(e){console.log(e.name);}
        try{value++;}catch(e){console.log(e.name);}
        holder.a++;
        console.log(value,holder.a);
    """, "TypeError\nTypeError\n1 2"),
    "shadow": ("""
        import {value,inc} from './counter.mjs';
        function get(value){return ()=>value;}
        function read(){return value;}
        let f=get(3);inc();
        {let value=5;console.log(value);}
        console.log(f(),read(),value,({value}).value,({value:9}).value);
    """, "5\n3 2 2 2 9"),
    "class": ("""
        import {C,inc} from './counter.mjs';
        let c=new C();console.log(c.get());inc();console.log(c.get(),c instanceof C);
    """, "3\n4 true"),
    "receiver": ("""
        import {receiver} from './counter.mjs';
        import * as obj from './counter.mjs';
        console.log(this===undefined,(()=>this===undefined)(),receiver(),obj.receiver(),typeof arguments);
    """, "true true true false undefined"),
    "late": ("inc();console.log(value);import {value,inc} from './counter.mjs';", "2"),
    "multi": ("""
        import /* a */ { value
          as current, inc,
        } from
          "./counter.mjs"
        inc();console.log(current);
    """, "2"),
    "relay": ("""
        import d,{counter,other,inc,ns} from './relay.mjs';
        inc();console.log(d,counter,other,ns.value);
    """, "2 2 4 2"),
    "forward": ("import d,{x,inc,alt} from './forward.mjs';inc();console.log(d,x,alt);", "2 2 4"),
    "diamond": ("""
        import * as all from './both.mjs';
        all.inc();console.log(all.a,all.b,all.value,typeof all.default);
    """, "1 2 2 undefined"),
    "dense-stars": ("import {n,inc} from './star0.mjs'; inc();console.log(n);", "2"),
    "ambiguous-namespace": ("import * as ns from './ambig.mjs';console.log(typeof ns.value,ns.alt);", "undefined 2"),
    "prefer": ("import {value} from './prefer.mjs';console.log(value);", "99"),
    "cycle": ("import {read} from './cycle-a.mjs';console.log(read());", "a\nab"),
    "cycle-tdz": ("import {v} from './tdz-a.mjs';console.log(v);", "ReferenceError\n3"),
    "cycle-star": ("import {a,b} from './star-a.mjs';console.log(a,b);", "1 2"),
    "paths": ("import {value as n} from './counter.mjs';import {value} from './sub/one.mjs';console.log(n,value);", "2 2"),
    "defaults": ("""
        import fn from './def1.mjs';
        import C from './def2.mjs';
        import n,{z} from './def3.mjs';
        import fun,{fun as f} from './def4.mjs';
        console.log(fn(2),new C().get(),n,z,fun===f,await f());
    """, "3 3 2 5 true 4"),
    "patterns": ("import {a,c,x,y} from './pattern.mjs';console.log(a,c,x,y);", "1 2 3 4"),
    "effect": ("import './effect.mjs';import '././effect.mjs';console.log('main');", "effect\nmain"),
    "sync": ("import {read} from './sync.mjs';console.log('main');", "dep\nmain\nqueued"),
    "hot": ("""
        import {value,inc} from './counter.mjs';
        function f(){return value;}
        let s=0;
        for(let i=0;i<5000;i++){inc();s+=f();}
        console.log(s,value);
    """, "12507500 5001"),
    "await": ("const v=await Promise.resolve(4);console.log(v);", "4"),
    "order": ("""
        let log="";
        Promise.resolve(0).then(()=>{log+="p";});
        log+="a";await 1;console.log(log+"b");
    """, "apb"),
    "chain": ("const v=await Promise.resolve(4).then(x=>x+1);console.log(v);", "5"),
    "catch": ("try{await Promise.reject('error');console.log('resolved');}catch(e){console.log(e);}", "error"),
    "thenable": ("const v=await {then(r,j){r(5);j(3);}};console.log(v);", "5"),
    "async-dep": ("import {v} from './async.mjs';console.log(v);", "5"),
    "siblings": ("""
        import {v as a} from './order1.mjs';
        import {v as b} from './order2.mjs';
        console.log(a+b);
    """, "a1\nb1\na2\nb2\n3"),
    "deep": ("import {x} from './level62.mjs';console.log(x);", "63"),
    "mutate": ("""
        import {v,bump,read} from './mutate.mjs';
        console.log(v,read());await Promise.resolve().then(bump);console.log(v,read());
    """, "5 5\n6 6"),
    "meta": ("""
        import {me,grab} from './meta.mjs';
        console.log(typeof import.meta,me===grab(),import.meta===import.meta,
                    me===import.meta,typeof import.meta.url,me.url.endsWith('/meta.mjs'));
    """, "object true true false string true"),
    "dynamic": ("""
        let first=import('./effect.mjs'), second=import('./effect.mjs');
        console.log('first');
        let a=await first, b=await second;
        a.inc();
        console.log(a===b,b.value);
    """, "first\neffect\ntrue 2"),
    "dynamic-lazy": ("if(false)import('./effect.mjs');console.log('main');", "main"),
    "dynamic-static": ("""
        import * as ns from './effect.mjs';
        const other=await import('./effect.mjs');
        console.log(ns===other);
    """, "effect\ntrue"),
    "dynamic-then": ("import('./counter.mjs').then(m=>console.log(m.value));", "1"),
    "dynamic-missing": ("try{await import('./not-found.mjs');}catch(e){console.log('caught');}", "caught"),
    "dynamic-throw": ("""
        for(let i=0;i<2;i++){try{await import('./throws.mjs');}catch(e){console.log(e);}}
    """, "start\nfail\nfail"),
    "dynamic-reject": ("try{await import('./reject.mjs');console.log('lost');}catch(e){console.log(e);}", "module-failed"),
    "dynamic-nested": ("""
        async function read(){return (await import('./counter.mjs')).value;}
        console.log(await read());
    """, "1"),
    "template": ("""
        const x=`a${import.meta===import.meta}:${(await import("./counter.mjs")).value}`;
        console.log(x);
    """, "atrue:1"),
    "strict": ("try{unknown=3;}catch(e){console.log(e.name);}", "ReferenceError"),
    "uncaught": ("await Promise.reject('module-failed');console.log('lost');", REJECT),
    "failed-dep": ("import './reject.mjs';console.log('lost');", REJECT),
    "unsettled": ("import './pending.mjs';console.log('lost');", PENDING),
    "missing": ("import {none} from './counter.mjs';console.log('lost');", SYNTAX),
    "missing-local": ("const x=3;export {y};", SYNTAX),
    "duplicate": ("let v=1;export {v};export {v};", SYNTAX),
    "import-conflict": ("import {value} from './counter.mjs';const value=1;", SYNTAX),
    "ambiguous": ("import {value} from './ambig.mjs';console.log(value);", SYNTAX),
    "nested-await": ("function f(){return await 1;}console.log(f());", SYNTAX),
    "new-target": ("console.log(new.target);", SYNTAX),
    "return": ("return 3;", SYNTAX),
}

# This QuickJS build accepts a duplicate import/local binding, reports an
# unhandled rejection after a caught dynamic error, and blocks on a pending
# root. Node is the reference for these three additional checks.
NODE_ONLY = {"import-conflict", "dynamic-throw", "unsettled"}


def run(cmd, mode):
    try:
        proc = subprocess.run(cmd, capture_output=True, timeout=10)
    except subprocess.TimeoutExpired:
        return "<timeout>"
    out = proc.stdout.decode(errors="backslashreplace").rstrip("\n")
    err = proc.stderr.decode(errors="backslashreplace")
    if proc.returncode == 0:
        return out
    if mode in ("node", "quickjs"):
        if not out and proc.returncode == 1 and "SyntaxError" in err:
            return SYNTAX
        if not out and proc.returncode == 1 and "module-failed" in err:
            return REJECT
        if not out and proc.returncode == 13 and "unsettled" in err:
            return PENDING
    else:
        if proc.returncode == 1 and out.startswith("Module error:"):
            return SYNTAX
        if not out and proc.returncode == 2 and err.strip() == "Uncaught module-failed":
            return REJECT
        if not out and proc.returncode == 13 and "Top-level await is pending" in err:
            return PENDING
    return f"exit {proc.returncode} {out} {err}"


def check(name, source, expected, opt, root):
    d = opt.build
    src = root / "src"
    entry = src / ("entry.js" if name.startswith("script-") else "entry.mjs")
    entry.write_text(source + "\n", encoding="utf-8")
    cmds = {
        "cli": [d/"xjs", "run", entry],
        "interp": [d/"xjs", "--no-jit", "run", entry],
    }
    if opt.reference:
        # Node 26 does not load text modules.
        if name != "resource-text":
            cmds["node"] = ["node", entry]
        if name not in NODE_ONLY:
            cmds["quickjs"] = ["bench/quickjs/qjs", entry]
    for mode, cmd in cmds.items():
        yield mode, run(cmd, mode)

    bc = root / (name + ".xjb")
    result = run([d/"xjs", "compile", entry, bc], "compile")
    if expected == SYNTAX:
        yield "compile", result if not bc.exists() else "wrote invalid bytecode"
        return
    if name == "patterns":
        magic = b"XJB8"
    elif name.startswith("generator-") or name == "namespace-write":
        magic = b"XJB7"
    else:
        magic = b"XJB6"
    if not result.startswith("Compiled ") or not bc.is_file() or bc.read_bytes()[:4] != magic:
        yield "compile", f"invalid module bytecode {result!r}"
        return

    # Make every original path inaccessible for both bytecode readers.
    hidden = root / "offline"
    src.rename(hidden)
    try:
        yield "run-bc", run([d/"xjs", "run-bc", bc], "run-bc")
        yield "rt", run([d/"xjs-rt", bc], "rt")
    finally:
        hidden.rename(src)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build"))
    parser.add_argument("--reference", action="store_true", help="also verify against Node and QuickJS")
    parser.add_argument("cases", nargs="*")
    opt = parser.parse_args()
    failed = total = 0
    with tempfile.TemporaryDirectory(dir=opt.build) as td:
        root = Path(td)
        for path, source in FILES.items():
            target = root / "src" / path
            target.parent.mkdir(exist_ok=True, parents=True)
            target.write_text(source + "\n", encoding="utf-8")
        for name in opt.cases or CASES:
            source, expected = CASES[name]
            for mode, actual in check(name, source, expected, opt, root):
                total += 1
                want = expected
                if name == "namespace-names" and mode in ("node", "quickjs"):
                    # Both references use index order here. ModuleNamespaceCreate
                    # requires lexicographic UTF-16 order even for index strings.
                    want = expected.replace("10,2,", "2,10,")
                if name == "dynamic-computed" and mode in ("run-bc", "rt"):
                    # A computed path outside the bundle cannot read the original files.
                    want = "TypeError"
                if actual != want:
                    failed += 1
                    print(f"{name} {mode}: expected {want!r}, got {actual!r}")
    print(f"Passed {total-failed}/{total} checks")
    return bool(failed)


if __name__ == "__main__":
    raise SystemExit(main())
