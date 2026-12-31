# XJS Engine
# tests/semantics.py    2026-12-28
#  ______     __  __     ______     ______     __     __
# /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
# \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
#  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
#   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
#
# @link    : https://github.com/shezw/xjs
# @author  : shezw
# @email   : hello@shezw.com

"""Run focused script regressions against the CLI, interpreter, runtime and C host."""

import argparse
import subprocess
import tempfile
from pathlib import Path

# Each case must produce exactly the expected output. None means an early
# SyntaxError. Keep separate scripts so exceptions cannot mask other cases.
CASES = {
    "block-captured-descriptor": ("""
        function install(p) {
            Object.defineProperty(p,'onmessage',{configurable:true,
                get(){return this.value},set(v){this.value=v}});
            {
                const desc=Object.getOwnPropertyDescriptor(p,'onmessage');
                Object.defineProperty(p,'onmessage',{
                    get(){return desc.get.call(this)},
                    set(v){desc.set.call(this,v);this.started=true}});
            }
            class Channel {}
            return new Channel();
        }
        const p={}; install(p); const port=Object.create(p);
        port.onmessage=42;
        console.log(port.onmessage,port.started);
    """, "42 true"),
    "descriptor-inherited-mutation": ("""
        function add(o,key,d) { Object.defineProperty(o,key,d); }
        const obj={};
        for (let i=0;i<100;i++) add(obj,'x',{configurable:true,value:i});
        let hits=0;
        const child=Object.create({get enumerable(){++hits;this.value=41;return true}});
        child.value=10;
        add(obj,'y',child);
        const other=Object.create({get configurable(){this.value=42;return true}});
        other.value=0;
        add(obj,'z',other);
        console.log(obj.x,obj.y,obj.z,hits,Object.keys(obj).join(','));
    """, "99 41 42 1 y"),
    "block-capture-through-handler": ("""
        function probe() {
            let a=[];
            while (true) {
                let n=17;
                a.push(()=>n);
                try { break; } catch (e) {}
            }
            let x=91;
            for(let i=0;i<3;i++) {
                let n=i;
                a.push(()=>n);
                try { continue; } finally { n+=3; }
            }
            return [a[0](),a[1](),a[2](),a[3](),x].join(',');
        }
        console.log(probe());
    """, "17,3,4,5,91"),
    "block-capture-before-reuse": ("""
        function probe() {
            const fs=[];
            for(let j=0;j<4;j++) {
                const n=j*2;
                fs.push(()=>n);
                if(j===0)continue;
                if(j===2)break;
            }
            { let n='outer'; fs.push(()=>()=>n); n+='!'; }
            const overwrite=9;
            return [fs[0](),fs[1](),fs[2](),fs[3]()(),overwrite].join(',');
        }
        console.log(probe());
    """, "0,2,4,outer!,9"),
    "jit-resume-arguments": ("""
        function edit(x, y) { x++; return x + y; }
        function repeat(fn) {
            let result;
            for (let i=0; i<100; i++) result=fn(10, i===99 ? 'x' : 0);
            return result;
        }
        console.log(repeat(edit));
    """, "11x"),
    "jit-resume-capture": ("""
        function make() {
            let n=0;
            return function step(x) { n++; return n+x; };
        }
        function repeat(fn, last) {
            let result;
            for (let i=0; i<100; i++) result=fn(i===99 ? last : 0);
            return result;
        }
        const a=make(), b=make();
        let hits=0;
        console.log(repeat(a,'x'), a(0), repeat(b,{valueOf(){hits++; return 7;}}), b(0), hits);
    """, "100x 101 107 101 1"),
    "jit-receiver-and-super": ("""
        class Base {
            constructor() { this.count=0; this.value=0; }
            bump(k) { this.count++; this.value+=k; }
            read() { return this.count; }
        }
        class Mid extends Base {}
        class Child extends Mid { read() { return super.read()+1; } }
        function update(o, last) {
            for (let i=0; i<120; i++) o.bump(i===119 ? last : 1);
        }
        function total(o) {
            let sum=0;
            for (let i=0; i<120; i++) sum+=o.read();
            return sum;
        }
        const obj=new Child();
        update(obj,'!');
        console.log(obj.value, obj.count, total(obj));
        Mid.prototype.read=function(){return 21;};
        console.log(total(obj));
        Mid.prototype.bump=function(){this.count+=2;};
        update(obj,1);
        console.log(obj.count);
    """, "119! 120 14520\n2640\n360"),
    "jit-prototype-replacement": ("""
        class Base { n(){return this.x;} }
        class Child extends Base {
            constructor(x){super();this.x=x;}
            n(){return super.n()+this.x;}
        }
        function sum(a,b){
            let n=0;
            for(let i=0;i<100;i++) n+=a.n()+b.n();
            return n;
        }
        const a=new Child(1), b=new Child(2);
        console.log(sum(a,b));
        Base.prototype.n=function(){return this.x+1;};
        console.log(sum(a,b));
        Object.defineProperty(Base.prototype,'n',{get(){return function(){return this.x*3;}}});
        console.log(sum(a,b));
    """, "600\n800\n1200"),
    "jit-inherited-accessor": ("""
        let a=0, b=0;
        const base={get v(){return 2;}, set v(x){a+=x;}};
        const mid={__proto__:base}, obj={__proto__:mid};
        function act(o){o.v=1; return o.v;}
        function repeat(o){
            let n=0;
            for(let i=0;i<80;i++) n+=act(o);
            return n;
        }
        console.log(repeat(obj),a,b);
        Object.defineProperty(mid,'v',{
            configurable:true, get(){return 3;}, set(x){b+=x;}
        });
        console.log(repeat(obj),a,b);
        delete mid.v;
        console.log(repeat(obj),a,b);
    """, "160 80 0\n240 80 80\n160 160 80"),
    "jit-compare-branch": ("""
        function classify(a,b) {
            let v=0;
            if(a===b) v+=1;
            if(a!==b) v+=2;
            if(a<b) v+=4;
            if(a<=b) v+=8;
            return v;
        }
        let n=0;
        for(let i=0;i<200;i++) n+=classify(i,i+1);
        const nan=0/0;
        console.log(n,classify(nan,1),classify(nan,nan),classify(-0,0),
                    classify(3.5,3),classify(2,2.5),classify('a','a'));
    """, "2800 2 2 9 2 14 9"),
    "jit-sqrt-conversion": ("""
        let calls=0;
        function root(v) { return Math.sqrt(v); }
        let sum=0;
        for(let i=0;i<100;i++) sum+=root(4);
        console.log(sum,root('16'),root({valueOf(){calls++;return 9;}}),calls,1/root(-0));
        try {root({valueOf(){calls++;return 1n;}});} catch(e){console.log(e.name,calls);}
        try {root(Symbol());} catch(e){console.log(e.name);}
    """, "200 4 3 1 -Infinity\nTypeError 2\nTypeError"),
    "jit-array-literals": ("""
        function node(p,i) { return [p ? p.key : 0, 'n'+i, typeof p, Array.isArray(p), i%7]; }
        let rows=new Array(1000);
        for(let i=0;i<rows.length;i++) rows[i]=node({key:i},i);
        console.log(rows[999].join('|'), node([], -2147483648).join('|'),
                    node(null, 2147483647).join('|'));
        function f(){return node(arguments,0)[3];}
        console.log(f(),Array.isArray(rows[33]),rows[20][1]===('n'+(10+10)));
    """, "999|n999|object|false|5 |n-2147483648|object|true|-2 0|n2147483647|object|false|1\nfalse true true"),
    "truthy-empty-string": ("""
        let hits=0;
        function present(s) { if(s) return 1; return 0; }
        for(let i=0;i<500;i++) hits+=present(i%2?'x':'');
        const empty='abc'.slice(1,1);
        console.log(hits,!!'',!empty,empty||'fallback',Boolean(empty),Boolean('0'));
    """, "250 false true fallback false true"),
    "class-method-descriptors": ("""
        class A {v=1; m(){} static n(){} static get z(){return 4;} get p(){return 1;}}
        const proto=A.prototype;
        console.log(Object.keys(proto).length,Object.keys(A).length,Object.keys(new A()).length,
                    proto.constructor===A,delete A.n,'n' in A,typeof proto.m.prototype);
        console.log(Object.getOwnPropertyDescriptor(proto,'m').enumerable,
                    Object.getOwnPropertyDescriptor(A,'z').get.name);
    """, "0 0 1 true true false undefined\nfalse get z"),
    "function-length-name": ("""
        const f=function(a,b=2,...tail){return tail.length;}, g=()=>0, C=class {x=()=>0;};
        const d=Object.getOwnPropertyDescriptor(f,'length');
        console.log(f.name,g.name,C.name,new C().x.name,(true?()=>1:()=>2).name==='',
                    f.length,f(1,2,3,4),d.writable,d.configurable,d.enumerable);
        console.log(delete f.length,Object.hasOwn(f,'length'),delete f.name,Object.hasOwn(f,'name'));
    """, "f g C x true 1 2 false true false\ntrue false true false"),
    "block-var-hoist": ("""
        let n=0;
        while(n++<3) {
            if (seen) break;
            var seen='yes';
            { var nested=2; }
        }
        console.log(seen,nested,n);
    """, "yes 2 2"),
    "switch-discriminant": ("""
        function label(v) {
            let result='';
            switch(typeof v) {
                case 'number': { if (v===1) { result='one'; } else { result='n'; } } break;
                case 'bigint': result='big'; break;
                default: result='other';
            }
            return result;
        }
        console.log(label('s'),label(1),label(2),label(1n));
    """, "other one n big"),
    "switch-middle-default": ("""
        function run(x){
            let s='';
            switch(x) {
                case 1: s+='a';
                default: s+='b';
                case 3: s+='c'; break;
                case 4: s+='d';
            }
            return s;
        }
        console.log(run(1),run(2),run(3),run(4));
    """, "abc bc c d"),
    "switch-duplicate-default": ("switch(1){default:break;default:break;}", None),
    "non-callable": ("""
        const calls=[()=>({}).missing(),()=>({}).then(),()=>null.map(),()=>({})(),()=>{let f=7;f();}];
        for (const fn of calls) {
            try {fn();console.log('missing');} catch(e) {console.log(e.name);}
        }
    """, "\n".join(["TypeError"]*5)),
    "wide": ("""
        for (const n of [63,64,65,70,257,513]) {
            const obj = {};
            for (let i=0; i<n; i++) obj['k'+i] = i;
            const copy = JSON.parse(JSON.stringify(obj));
            const spread = {...obj};
            const keys = Object.keys(copy);
            let count = 0;
            for (const k in obj) count++;
            let ok = keys.length === n && count === n && Object.keys(obj).length === n;
            for (let i=0; i<n; i++) {
                if (keys[i] !== 'k'+i || copy['k'+i] !== i || spread['k'+i] !== i) ok = false;
            }
            console.log(ok);
        }
    """, "\n".join(["true"]*6)),
    "json-order": ("""
        const a = {b:1,2:2,1:3,'01':4,'4294967295':5,'4294967294':6,a:7};
        console.log(JSON.stringify(a));
        console.log(Object.keys(a).join(','));
    """, '{"1":3,"2":2,"4294967294":6,"b":1,"01":4,"4294967295":5,"a":7}\n'
         '1,2,4294967294,b,01,4294967295,a'),
    "json-invalid": (r"""
        let count = 0;
        for (const v of ['{', '[', '[1,]', '{"a":1,}', 'true xyz', '1.', '1e+',
                         '01','-','"\\x20"','"\\u00g0"','"\t"','[1','{"a":1']) {
            try { JSON.parse(v); } catch(e) { if (e.name === 'SyntaxError') count++; }
        }
        console.log(count);
    """, "14"),
    "json-escape": (r"""
        const a = JSON.parse('{"\\u4e2d":"\\ud83d\\ude00\\b\\f\\u0000"}');
        console.log(a['中'] === '😀\b\f\0');
        console.log(JSON.stringify(a));
        console.log(JSON.stringify(JSON.parse('"\\ud800"')));
        console.log(JSON.stringify(JSON.parse('{"\\u0001":42}')));
    """, 'true\n{"中":"😀\\b\\f\\u0000"}\n"\\ud800"\n{"\\u0001":42}'),
    "json-cycle": ("""
        const a = {}; a.self = [a];
        try { JSON.stringify(a); } catch(e) { console.log(e.name); }
        const b = {a:1}; console.log(JSON.stringify([b,b]));
    """, 'TypeError\n[{"a":1},{"a":1}]'),
    "json-special": ("""
        console.log(typeof JSON.stringify(undefined));
        console.log(JSON.stringify([1/0,0/0,-1/0,-0,undefined,function(){}]));
        console.log(JSON.stringify({a:undefined,b:function(){},c:null}));
    """, 'undefined\n[null,null,null,0,null,null]\n{"c":null}'),
    "object-integrity": ("""
        const a=[1,,3];a.length=100;
        Object.seal(a);
        a[0]=5;a[1]=2;a.length=0;
        console.log(Object.isSealed(a),Object.isFrozen(a),a.length,a[0],1 in a,delete a[2]);
        Object.freeze(a);Object.seal(a);Object.preventExtensions(a);a[0]=9;
        console.log(Object.isFrozen(a),a[0],Object.isSealed(Object.preventExtensions({})));
    """, "true false 3 5 false false\ntrue 5 true"),
    "object-integrity-sparse": ("""
        const a=[]; a[1000000]=10;a.length=1100000;
        Object.seal(a);a[1000000]=20;a.length=12;
        console.log(a.length,a[1000000],delete a[1000000],Object.isSealed(a));
        Object.freeze(a);a[1000000]=30;
        console.log(a[1000000],Object.isFrozen(a),Object.keys(a).join());
    """, "1000001 20 false true\n20 true 1000000"),
    "object-reinsert": ("""
        const o={a:1,2:2,b:3,c:4,1:5,d:6};
        for(let i=0;i<1000;i++){delete o.b;o.b=i;delete o.a;o.a=i+1;}
        console.log(Object.keys(o).join(),JSON.stringify(o));
        delete o.c; o.c=7;
        console.log(Object.keys(o).join());
    """, "1,2,c,d,b,a {\"1\":5,\"2\":2,\"c\":4,\"d\":6,\"b\":999,\"a\":1000}\n1,2,d,b,a,c"),
    "object-proto-literal": ("""
        const p={x:5};const o={__proto__:p, ['__proto__']:42, y:8};
        console.log(o.x,o.__proto__,Object.keys(o).join());
        const q={__proto__:17,z:1};console.log(Object.keys(q).join(),Object.hasOwn(q,'__proto__'));
    """, "5 42 __proto__,y\nz false"),
    "json-duplicate-source": ("""
        const result=JSON.parse('{"x":0,"x":1.000}',(k,v,c)=>{
            if (k==='x') console.log(v,c.source);
            return v;
        });
    """, "1 1.000"),
    "json-callback-source": ("""
        const s='{"x":1.000,"y":1e0,"z":[1234567890123456789,-0,null]}';
        const out=JSON.parse(s,function(k,v,c){
            if(k==='x') this.y=2;
            console.log(k||'root',c.source);
            return v;
        });
        console.log(out.y);
    """, "x 1.000\ny undefined\n0 1234567890123456789\n1 -0\n2 null\nz undefined\nroot undefined\n2"),
    "object-duplicate-proto": ("({__proto__:0, '__proto__':null});", None),
    "collection-init": ("""
        function* pairs(){yield {0:'k',1:8};yield ['b',4];}
        const m=new Map(pairs()), s=new Set(m.keys());m.extra=5;s.extra=6;
        console.log(m.size,s.size,m.get('k'),s.has('b'),s['size']);
        let closed=0;function* bad(){try{yield 4;}finally{closed++;}}
        try{new Map(bad());}catch(e){console.log(e.name,closed);}
    """, "2 2 8 true 2\nTypeError 1"),
    "collection-update": ("""
        const m=new Map([[1,2],[2,3]]),seen=[];
        m.forEach((v,k)=>{seen.push(v);if(k===1){m.clear();m.set(4,5);}});
        console.log(seen.join(),m.size);
        m.forEach=function(){return 18;};console.log(m.forEach());
        console.log(1/[...new Set([-0])][0]);
    """, "2,5 1\n18\nInfinity"),
    "collection-operations": ("""
        const a=new Set([1,2,3]),b=new Set([4,2]);
        console.log([...a.union(b)].join(),[...a.intersection(b)].join(),[...a.difference(b)].join());
        console.log([...a.symmetricDifference(b)].join(),a.isSubsetOf(b),a.isSupersetOf(b),a.isDisjointFrom(b));
        const m=new Map();m.set('a',undefined);
        console.log(m.getOrInsert('a',1),m.getOrInsertComputed('b',k=>{m.set(k,5);return 6;}),m.get('b'));
    """, "1,2,3,4 2 1,3\n1,3,4 false false false\nundefined 6 6"),
    "collection-close": ("""
        const s=new Set([1,2,3]);let closed=0;
        const o={size:2,has(){return false;},*keys(){try{yield 1;yield 4;}finally{closed++;}}};
        console.log(s.isDisjointFrom(o),s.isSupersetOf(o),closed);
    """, "false false 2"),
    "collection-gc": ("""
        let s=new Set([1,2,3]),a=[];
        const t={size:4,keys(){},has(i){if(i===1){s.delete(2);s.add(4);}
        for(let j=0;j<64;j++){let m=new Map([[j,1]]);}a.push(i);return i!==3;}};
        console.log([...s.intersection(t)].join(),a.join());
    """, "1,4 1,3,4"),
    "numeric-string-grammar": ("""
        console.log(Number('0b101'),Number('0o17'),Number('0x1ffffffffffeff'),
            Number('-0x11'),Number('INFINITY'),Number('Infinity'),Number('0x1.8p2'));
    """, "5 15 9007199254740735 NaN NaN Infinity NaN"),
    "bigint-coercion-order": ("""
        let log='';
        const bits={valueOf(){log+='a';return 8}}, n={valueOf(){log+='b';return '255'}};
        const x=BigInt.asIntN(bits,n);
        try{BigInt.asUintN(-1,n)}catch(e){log+=e.name}
        console.log(String(x),log,String(BigInt({valueOf(){return 21}})));
    """, "-1 abRangeError 21"),
    "power-coercion-order": ("""
        let log='';
        function operand(k,v){log+=k;return {valueOf(){log+=k;return v}}}
        try{operand('a',Symbol())**operand('b',2)}catch(e){log+=e.name}
        console.log(log,1**NaN,(-1)**Infinity,(-2)**2,2**-2);
    """, "abaTypeError NaN NaN 4 0.25"),
    "power-unary-early-error": ("""
        let a=-2 ** 2;
    """, None),
    "wide-prefix": ("""
        const points=[];for(let i=0;i<10000;i++)points.push(0x1F600);
        const s=String.fromCodePoint.apply(null,points),t=s+'A',u=s+'B',w=t+s;
        console.log(s.length,s[0].charCodeAt(0),s.codePointAt(0),s.charCodeAt(1),t[20000],u[20000],w.length,w[20000]);
        console.log(w.slice(19998,20003),s===String.fromCodePoint(...points),s===t.slice(0,20000));
    """, "20000 55357 128512 56832 A B 40001 A\n😀A😀 true true"),
    "wide-constant-index": (
        "const a=[" + ",".join(map(str, range(100000, 165550))) + "];"
        "function tag(t,n){return t.raw[0]+n;} const s='x';"
        "console.log(a.length,a[65535],a[65536],a[65549],s,tag`ok${9}`,"
        "123456789012345678901234567890n.toString());",
        "65550 165535 165536 165549 x ok9 123456789012345678901234567890"),
    "template-site": ("""
        function tag(t, v) { return [t, v]; }
        function site(v) { return tag`head${v}tail`; }
        const a=site(1), b=site(2), c=tag`head${3}tail`;
        console.log(a[0]===b[0],a[0]===c[0],a[1]+b[1]+c[1],
                    Object.isFrozen(a[0]),Object.isFrozen(a[0].raw),Object.keys(a[0]).join());
    """, "true false 6 true true 0,1"),
    "template-method": ("""
        const obj={value:5, tag(t,x){return this.value+x+t[0].length+t.raw[1].length;}};
        const tag=(t,x)=>x+t[0]+t[1];
        console.log(obj.tag`x${7}yz`,tag`a${tag`b${1}c`}d`,`4${0}` / 2 / 1);
    """, "15 1bcad 20"),
    "template-escape": ("""
        function tag(t) {return [t[0]===undefined, t.raw[0].length].join('|');}
        const value={valueOf(){return 1;},toString(){return 'str';}};
        console.log(tag`\\xGG`,tag`\\8`,`a${value}b`, '\\377'.charCodeAt(0));
    """, "true|4 true|2 astrb 255"),
    "string-argument-order": ("""
        let log='';
        const arg=(key,n)=>({valueOf(){log+=key;return n;}});
        let pos=arg('p',2),key={toString(){log+='k';return 'b';}};
        let x='abba'.indexOf(key,pos);
        let y='abba'.slice(arg('s',1),arg('e',3));
        let z='a,b,c'.split(',',arg('l',2)).join('');
        let w='a'.padStart(arg('n',3),key);
        console.log(x,y,z,w,log);
    """, "2 bb ab bba kpselnk"),
    "template-legacy-escape": ("""
        console.log(`\\07`);
    """, None),
    "strict-octal-escape": ("""
        'use strict'; console.log('\\377');
    """, None),
    "unescaped-line-break": ("""
        console.log("a
        b");
    """, None),
    "shape-index-runs": ("""
        const a={length:10000}, b={length:10000}, c={length:10000};
        for(let i=0;i<a.length;i++)a[i]=i;
        for(let i=0;i<5000;i++)b[i]=2*i;
        b.extra=7;
        for(let i=5000;i<b.length;i++)b[i]=2*i;
        for(let i=c.length-1;i>=9800;i--)c[i]=i;
        delete a[4444];
        console.log(4444 in a,4444 in b,a[4445],b[5000],c[9800],9799 in c);
        a[4444]=-1;
        console.log(a[0],a[4444],a[9999],b.extra,b[9999],10000 in b,Object.keys(a).length);
    """, "false true 4445 10000 9800 false\n0 -1 9999 7 19998 false 10001"),
    "radix-round": ("""
        console.log(0x1_0000_0000_0000_0000===2**64,0b1_010,0o1_234,0e+2,.12_5,1_2.3_4e+0_2);
        console.log(0x2000_0000_0000_01===2**53,0x2000_0000_0000_03===2**53+4,077,08,019.125);
    """, "true 10 668 0 0.125 1234\ntrue true 63 8 19.125"),
    "lhs-snapshot": ("""
        function change(){
            let x=1,y=4;
            function rhs(){y=1;return 3}
            x+=(x=3); y*=rhs();
            return [x,y];
        }
        let a; (a)=7; const b=(a)++; ++((a));
        console.log(change().join(':'),a,b);
    """, "4:12 9 7"),
    "local-compound-order": ("""
        function run() {
            let n=3, y=5, s=0;
            for(let i=0;i<10000;i++) s+=(i&7);
            const a=n*(n=4), b=n+(n=5), c=n<<(n=2), d=n*(false?1:y);
            n+=(n=8);
            const before=n;
            n+=(n++&7);
            return [s,a,b,c,d,before,n].join('|');
        }
        function captured() {
            let n=2, mask=3;
            for(let i=0;i<2;i++) {
                n+=(mask&7);
                mask={valueOf(){n=100;return 2}};
            }
            return n;
        }
        console.log(run(),captured());
    """, "35000|12|9|20|10|10|12 7"),
    "delete-name": ("""
        var declared=1; implicitProperty=3;
        console.log(delete declared,delete (implicitProperty),typeof implicitProperty,delete absent);
    """, "false true undefined true"),
    "delete-members": ("""
        let a={get x(){throw 'getter'},y:2},b={z:3},absent;
        console.log(delete (a.x),delete (1,a.y),delete ((b['z'])),delete absent?.z,a.y,'z' in b);
        class C {#x=1; f(){return [delete ((1,this.#x)),delete(true&&this.#x),this.#x]}}
        console.log(new C().f().join(','));
    """, "true true true true 2 false\ntrue,true,1"),
    "destructure-call-order": ("""
        let seq='',out={};
        function target(){seq+='t';return out}
        function key(){seq+='k';return {toString(){seq+='s';return 'x'}}}
        ({v:target()[key()]}={get v(){seq+='g';return 3}});
        console.log(seq,out.x);
    """, "tkgs 3"),
    "immutable-globals": ("""
        NaN=3; Infinity=0; undefined=4;
        console.log(NaN!==NaN,Infinity,typeof undefined,delete NaN,delete Infinity,delete undefined);
        try{(function(){'use strict'; Infinity=1;})()}catch(e){console.log(e.name)}
        function shadow(Infinity,undefined,NaN){Infinity=3;undefined=4;NaN=5;console.log(Infinity,undefined,NaN)}
        shadow();
    """, "true Infinity undefined false false false\nTypeError\n3 4 5"),
    "json-callbacks": ("""
        const obj={a:1,b:2,c:{a:4,x:9}};
        console.log(JSON.stringify(obj,['c','a','c',null]));
        console.log(JSON.stringify(obj,(k,v)=>k==='b'?undefined:typeof v==='number'?v+1:v));
        console.log(JSON.stringify({a:{toJSON(k){return k+'!';}}, get b(){return 7;}}));
        console.log(JSON.stringify({toJSON(){return 17;}}));
        const n=JSON.parse('{"a":1,"b":[2,3]}', function(k,v){
            if(k==='a')return undefined;
            return typeof v==='number'?v*2:v;
        });
        console.log(JSON.stringify(n));
        console.log(JSON.parse('1',(k,v)=>v+2));
    """, '{"c":{"a":4},"a":1}\n{"a":2,"c":{"a":5,"x":10}}\n{"a":"a!","b":7}\n17\n{"b":[4,6]}\n3'),
    "json-callback-side-effects": ("""
        try { JSON.stringify({get value(){throw 11;}}); } catch(e){console.log(e);}
        try { JSON.stringify([1],(k,v)=>{if (k==='0') throw 12;return v;}); } catch(e){console.log(e);}
        try { JSON.parse('{"x":1}',(k,v)=>{throw 13;}); } catch(e){console.log(e);}
        const data={a:2,b:3};
        console.log(JSON.stringify(data,function(k,v){
            if(k==='a'){delete this.b;this.other=4;}
            return v;
        }));
        console.log(JSON.stringify([undefined,1n],(k,v)=>typeof v==='bigint'?String(v):v));
        console.log(JSON.stringify([1,{x:2}],null,2));
    """, '11\n12\n13\n{"a":2}\n[null,"1"]\n[\n  1,\n  {\n    "x": 2\n  }\n]'),
    "json-callback-gc": ("""
        function churn(){
            for(let i=0;i<10000;i++) { let t={tag:i}; if (t.tag<0) throw 1; }
        }
        const value = {toJSON(){return {x:[{a:3},{a:4}]};}};
        const s = JSON.stringify(value, function(k,v){ if(k==='0')churn(); return v; });
        console.log(s);
        console.log(JSON.parse(s,function(k,v){if(k==='a'){churn();return v*2;}return v;}).x[1].a);
    """, '{"x":[{"a":3},{"a":4}]}\n8'),
    "json-precision": ("""
        const s = '1.2345678901234567';
        console.log(JSON.parse(JSON.stringify(JSON.parse(s))) === JSON.parse(s));
        console.log(JSON.parse('1234567890123456789012345678901234567890123456789012345678901234567890e-69') < 2);
        console.log(1/JSON.parse('-0') < 0);
    """, "true\ntrue\ntrue"),
    "utf16": (r"""
        const s = '中😀文';
        console.log(s.length, s['length'], s[0], s['3'], typeof s[4]);
        console.log(s.charCodeAt(0), s.charCodeAt(1), s.charCodeAt(2));
        console.log(s.at(-1), s.at(-2).charCodeAt(0), s.charAt(4)==='');
        console.log(s.codePointAt(1),s.codePointAt(2),typeof s.codePointAt(4));
        console.log(s.slice(1,3),s.slice(-1),s.slice(1,2)+s[2] === '😀');
        console.log('\uD83D\uDE00'==='😀', '\u{1F600}'==='😀');
        console.log(s.split('').length,[...s].length);
        let text = ''; for (const c of s) text += c + '-'; console.log(text);
    """, "4 4 中 文 undefined\n20013 55357 56832\n文 56832 true\n128512 56832 undefined\n"
         "😀 文 true\ntrue true\n4 3\n中-😀-文-"),
    "utf16-search": (r"""
        const s='a😀文😀';
        console.log(s.indexOf('文'),s.indexOf('😀',2),s.indexOf(''),s.indexOf('',20));
        console.log(s.startsWith('文',3), s.endsWith('😀',3), s.includes('文',4));
        console.log(s.indexOf('\ude00'),s.includes('\ud83d'),'\uE000' > '😀');
        console.log('😀文'.startsWith('\ud83d'), s.endsWith('\ude00'), s.includes('😀文'));
        console.log('😀'.startsWith('\ude00'), s.endsWith('\ud83d'), s.includes('\ud83d文'));
        console.log('a\0b'.includes('\0b'), ''.endsWith(''), 'a'.startsWith('abc'));
    """, "3 4 0 6\ntrue true false\n2 true true\ntrue true true\nfalse false false\ntrue true false"),
    "utf16-collections": (r"""
        console.log(new Set('中😀😀').size,Array.from('中😀😀').length);
        console.log(String.fromCharCode(0xD83D,0xDE00)===String.fromCodePoint(0x1F600));
        const s='a😀文😀';
        console.log(s.split('').join('')===s,s.split(undefined,0).length);
        console.log(JSON.stringify(s.split('\uD83D')));
        console.log('a😀b'.padEnd(6,'中'),'a😀b'.padStart(6,'😀'));
        console.log(String.fromCharCode(1e100,Infinity,-Infinity)==='\0\0\0');
    """, '2 3\ntrue\ntrue 0\n["a","\\ude00文","\\ude00"]\na😀b中中 😀a😀b\ntrue'),
    "utf16-invalid": (r"const x='\u{}';", None),
    "utf16-invalid-high": (r"const x='\u{110000}';", None),
    "utf16-invalid-short": (r"const x='\u0f';", None),
    "json-dynamic-keys": (r"""
        const k="dyn"+"amic";
        const o=JSON.parse('{"dynamic":1}');
        console.log(o[k],JSON.stringify(o),Object.keys(o)[0]===k);
        const priv=JSON.parse('{"\\u0001p3:#a":7,"#a":2}');
        console.log(JSON.stringify(priv));
    """, '1 {"dynamic":1} true\n{"\\u0001p3:#a":7,"#a":2}'),
    "private-factory": ("""
        function make(x) {
            return class {
                #id=x;
                #m(){return 1;}
                has(o){return #id in o && #m in o;}
                read(o){return o.#id;}
                write(o){o.#id=17;}
                method(){return this.#m;}
            };
        }
        const A=make(1), B=make(2);
        const a=new A(), b=new B();
        console.log(a.has(a),a.has(b),b.has(a),a.read(a),b.read(b));
        console.log(a.method()===new A().method(),a.method()===b.method());
        try{a.read(b);}catch(e){console.log(e.name);}
        try{a.write(b);}catch(e){console.log(e.name);}
        console.log(b.read(b));
    """, "true false false 1 2\ntrue false\nTypeError\nTypeError\n2"),
    "private-loop": ("""
        const list=[];
        for(let i=0;i<4;i++){
            class A { #id=i; get(){return this.#id;} has(o){return #id in o;} }
            list.push(new A());
        }
        console.log(list.map(x=>x.get()).join(','),list[3].has(list[0]),list[2].has(list[2]));
    """, "0,1,2,3 false true"),
    "private-nested": ("""
        class A {
            inner(){
                const a=this;
                class B {get(){return a.#id;}}
                class C {get(){return this.#id;} has(o){return #id in o;} #id=27;}
                return [new B(),new C()];
            }
            #id=13;
        }
        const a=new A(), [b,c]=a.inner();
        console.log(b.get(),c.get(),c.has(a),c.has(c));
    """, "13 27 false true"),
    "private-accessors": ("""
        class A {
            #v=2;
            set #x(v){this.#v=v+1;}
            get #x(){return this.#v;}
            get #y(){return 1;}
            set #z(n){}
            go(){
                this.#x+=3;
                console.log(this.#x, #x in this);
                try{this.#y=0;}catch(e){console.log(e.name);}
                try{return this.#z;}catch(e){console.log(e.name);}
            }
        }
        new A().go();
    """, "6 true\nTypeError\nTypeError"),
    "private-static": ("""
        class A {
            static n=this.#f();
            static #f(){return 7;}
            static #x=0;
            static get #value(){return this.#x;}
            static set #value(n){this.#x=n;}
            static{this.#value=this.n+4;}
            static read(){return this.#value;}
            static has(o){return #x in o;}
        }
        class B extends A{}
        console.log(A.n,A.read(),A.has(A),A.has(B));
        try{B.read();}catch(e){console.log(e.name);}
    """, "7 11 true false\nTypeError"),
    "private-init": ("""
        class A {
            before=#a in this;
            hasM=#m in this;
            v=this.#m();
            #a=2;
            after=#a in this;
            #m(){return 7;}
            change(){this.#m=null;}
            inc(){return ++this.#a;}
        }
        const a=Object.freeze(new A());
        console.log(a.before,a.hasM,a.after,a.v,a.inc(),Object.keys(a).join(','));
        try{a.change();}catch(e){console.log(e.name);}
    """, "false true true 7 3 before,hasM,v,after\nTypeError"),
    "private-ctor": ("""
        class A{#x=7;constructor(n=this.#x){this.n=n;}get(){return this.#x;}}
        class B extends A{#x=this.get()*2;constructor(){super();this.#x+=3;}sum(){return this.#x+this.n;}}
        const b=new B();
        console.log(b.get(),b.sum());
    """, "7 24"),
    "private-arrow": ("""
        class A {
            #x=1;
            arrow=()=>this.#x;
            method(){return ()=>()=>this.#x+1;}
            static y=2;
            static f=()=>this.y;
        }
        const a=new A(),g=a.arrow;
        console.log(g(),a.method()()(),A.f());
    """, "1 2 2"),
    "private-gc": ("""
        function make(v){
            return class {#a=v; #f(){return this.#a;} get #y(){return this.#f();}read(){return this.#y;}};
        }
        const C=make(7),a=new C();
        for(let i=0;i<20000;i++){const u={x:i};}
        console.log(a.read(),new C().read(),JSON.stringify(a));
    """, "7 7 {}"),
    "class-field-definition": ("""
        let count=0;
        const from="outer";
        class A{set x(v){count++;}}
        class B extends A{
            x=5; y; source=from; static get z(){return 1;} static z=2;
            constructor(from){super();this.arg=from;}
        }
        const b=new B('inner');
        console.log(count,b.x,Object.hasOwn(b,'y'),B.z,b.source,b.arg);
    """, "0 5 true 2 outer inner"),
    "class-computed": ("""
        let n=0;
        class A{["x"+(++n)]=4;static ["y"+(++n)]=7;["m"+(++n)](){return this.x1;}}
        const a=new A(),b=new A();
        console.log(n,a.x1,b.m3(),A.y2);
        try{class C{[C.x](){}}}catch(e){console.log(e.name);}
    """, "3 4 4 7\nReferenceError"),
    "class-super": ("""
        class A{m(){return 1;}static m(){return 2;}static get b(){return this.a+1;}}
        class B extends A{#x=super.m();static y=super.m();static a=7;static c=super.b;get(){return this.#x;}}
        console.log(new B().get(),B.y,B.c);
    """, "1 2 8"),
    "class-locals": ("""
        const C=class Nested {static self=Nested; get(){return Nested;}};
        console.log(C.self===C,new C().get()===C,typeof Nested);
        class A{static get(){return A;}}
        const B=A;
        A=42;
        console.log(B.get()===B);
    """, "true true undefined\ntrue"),
    "private-undeclared": ("class A{f(){return this.#x;}}", None),
    "private-duplicate": ("class A{#x;#x;}", None),
    "private-duplicate-static": ("class A{#x;static #x;}", None),
    "private-mixed-accessors": ("class A{get #x(){return 1;}static set #x(n){}}", None),
    "private-duplicate-get": ("class A{get #x(){} set #x(v){} get #x(){}}", None),
    "private-get-arity": ("class A{get #x(n){return n;}}", None),
    "private-set-arity": ("class A{set #x(){}}", None),
    "private-invalid-name": ("class A{#constructor;}", None),
    "private-delete": ("class A{#x;f(){delete this.#x;}}", None),
    "class-static-return": ("class A{static{return 1;}}", None),
    "class-init-arguments": ("function f(){class A{x=arguments[0];}}", None),
    "class-init-await": ("class A{static x=await 1;}", None),
    "class-field-separator": ("class A{x=1 foo(){}}", None),
    "class-static": ("""
        class A {static a=3;static b=A.a;static #f(){return 5;}static read(){return this.#f();}}
        console.log(A.b,A.read());
    """, "3 5"),
    "arrow-derived-context": ("""
        class Base {
            constructor(x) { this.x=x; this.type=new.target; }
            read() { return this.x; }
        }
        class Child extends Base {
            #n=100;
            constructor(x) {
                const before=()=>()=>this;
                let caught=false;
                try { before()(); } catch(e) { caught=e instanceof ReferenceError; }
                const init=()=>()=>super(x);
                const got=init()();
                this.ok=caught && before()()===got && got===this;
            }
            read(y) {
                const f=()=>()=>[super.read(),this.#n,arguments[0],new.target===undefined].join('/');
                return f()();
            }
        }
        const obj=new Child(7);
        console.log(obj.ok,obj.type===Child,obj.read("p"));
    """, "true true 7/100/p/true"),
    "arrow-derived-spread": ("""
        class Base {constructor(value){return {value};}}
        class Child extends Base {
            b=this.value+1;
            constructor(...xs){
                const read=()=>this;
                const run=()=>()=>super(...xs);
                const result=run()();
                this.same=read()===result;
            }
        }
        const c=new Child(6);
        console.log(c.value,c.b,c.same);
    """, "6 7 true"),
    "arrow-derived-finally": ("""
        class A {constructor(n){return {n};}}
        class B extends A {
            y=this.n+1;
            constructor(n) {
                const run=()=>super(n);
                try { return undefined; } finally { run(); }
            }
        }
        class C extends A {
            constructor(){ try { return; } finally { super(3); } }
        }
        console.log(new B(4).y,new C().n);
    """, "5 3"),
    "arrow-derived-duplicate": ("""
        let count=0, fields=0;
        class A {constructor(){count++;}}
        class B extends A {
            field=++fields;
            constructor() {
                const run=()=>super();
                run();
                try{run();}catch(e){this.duplicate=e instanceof ReferenceError;}
            }
        }
        const b=new B();
        console.log(count,fields,b.duplicate);
    """, "2 1 true"),
    "super-spread": ("""
        class Base {constructor(a,b,c,d){this.n=a+b+c+d;}}
        class Box extends Base {
            #id=3;
            constructor(...args){super(1,...args,4);}
            read(){return this.n+this.#id;}
        }
        console.log(new Box(2,3).read());
    """, "13"),
    "spread-window": ("""
        const values=[];
        for(let i=0;i<255;i++) values.push(i);
        function f(){return arguments.length+':'+arguments[254];}
        class A {constructor(){this.v=f(...arguments);}}
        class B extends A {}
        class C extends A {constructor(...args){super(...args);}}
        console.log(f(...values),new A(...values).v,new B(...values).v,new C(...values).v);
    """, "255:254 255:254 255:254 255:254"),
    "argument-context": ("""
        function g(){return arguments[0];}
        function f(a,...rest){return g(3)+arguments[0]+arguments[1]+rest.length;}
        function outer(){return ()=>()=>arguments[0];}
        const read=outer(7);
        console.log(g(5),f(1,2),read(8)());
    """, "5 7 7"),
    "constructor-context": ("""
        function probe(){return new.target;}
        function fail(){throw arguments[0];}
        class C {
            constructor(x){
                this.target=()=>()=>new.target;
                const ok=probe()===undefined;
                try{fail(5);}catch(e){console.log(ok,new.target===C,arguments[0],e);}
            }
        }
        const c=new C(4);
        console.log(c.target()()===C);
    """, "true true 4 5\ntrue"),
    "caller-arguments-gc": ("""
        function work(fail){
            let keep;
            for(let i=0;i<20000;i++) keep=[i];
            if(fail)throw arguments[1];
            return arguments[1];
        }
        function run(){
            console.log(work(false,3),arguments[0],arguments.length);
            console.log(work(...[false,4]),arguments[0],arguments.length);
            try{work(true,5);}catch(e){console.log(e,arguments[0],arguments.length);}
        }
        run(11,22);
    """, "3 11 2\n4 11 2\n5 11 2"),
    "super-arguments-gc": ("""
        class A {
            constructor(){
                let keep;
                for(let i=0;i<20000;i++) keep=[i];
                this.n=arguments[0];
            }
        }
        class B extends A {constructor(){
            super(3);
            console.log(this.n,arguments[0],arguments.length);
        }}
        new B(11,22);void 0;
    """, "3 11 2"),
    "loop-return-context": ("""
        function hot(n){
            let sum=0;
            for(let i=0;i<n;i++)sum+=i&3;
            return sum;
        }
        class C {constructor(x){
            const sum=hot(100000);
            console.log(new.target===C,arguments[0],sum);
        }}
        new C(7);void 0;
    """, "true 7 150000"),
    "super-spread-receiver": ("""
        class A {constructor(o){return o;}}
        class B extends A {#x=2; static has(o){return #x in o;}}
        class C extends B {#y=3; static has(o){return #y in o;}}
        const o={};
        const c=new C(...[o]);
        console.log(c===o,B.has(o),C.has(o));
    """, "true true true"),
    "async-context": ("""
        class Task {
            async run() {
                const read=()=>arguments[0];
                const first=read();
                await Promise.resolve().then(()=>{for(let j=0;j<5000;j++){const obj={j};}});
                const nested=async()=>{await 1;return arguments[0].a+read().a;};
                console.log(first===arguments[0],await nested());
            }
        }
        new Task().run({a:7}); void 0;
    """, "true 14"),
    "super-property": ("""
        class A {
            get v(){return this.k;}
            get method(){return function(x){return this.k+x;};}
            f(){return 1;}
        }
        class B extends A {
            k=3;
            read(){return super.v+super.method(4);}
            arrow(){return ()=>super.v+super.f();}
            f(){return super.f();}
        }
        const b=new B(), read=b.arrow();
        let n=0;
        for(let i=0;i<5000;i++){
            if(i===2500)A.prototype.f=function(){return 2;};
            n+=b.f();
        }
        console.log(b.read(),read(),n);
    """, "10 5 7500"),
    "await-script-name": ("""
        var await=2;
        function ordinary(await){return await+1;}
        async function read(){
            function inner(){await=ordinary(await);}
            inner();
            const pass=async v=>await v;
            console.log(await pass(5));
        }
        read(); console.log(await);
    """, "3\n5"),
    "await-static-arrow-default": ("class C {static {((x=await)=>0);}}", None),
    "await-async-parameter": ("async function f(await){}", None),
    "await-ordinary-body": ("function f(){return await 1;}", None),
    "construct-return-other-object": ("""
        function A(){return [42];}
        class B{constructor(){return function(){return 9;};}}
        const f=new B();
        console.log(new A()[0],f());
    """, "42 9"),
    "await-capture": ("""
        async function run(){
            let x=1;
            const get=()=>x, inc=()=>++x;
            Promise.resolve().then(inc);
            await 0;
            console.log(x,get());
            x=9;
            await Promise.resolve().then(inc);
            console.log(get(),x);
            return get;
        }
        run().then(f=>console.log(f())); void 0;
    """, "2 2\n10 10\n10"),
    "await-gc": ("""
        async function run(){
            let x=5;
            function get(){return x;}
            Promise.resolve().then(()=>{x++;for(let i=0;i<10000;i++){const item={i};}});
            await 1;
            x+=2;
            return get;
        }
        run().then(get=>console.log(get())); void 0;
    """, "8"),
    "await-multiple": ("""
        async function run(i){
            let x=i;
            const inc=()=>++x;
            for(let j=0;j<8;j++){await Promise.resolve().then(inc);x++;}
            return x;
        }
        Promise.all([run(1),run(2),run(3)]).then(a=>console.log(a.join(','))); void 0;
    """, "17,18,19"),
    "await-catch": ("""
        async function run(){
            let x=1,get;
            try {
                let inner=4;
                get=()=>x+inner;
                await Promise.reject(3);
            } catch(e) { x+=e; }
            return get;
        }
        run().then(g=>console.log(g())); void 0;
    """, "8"),
    "await-private": ("""
        class A {
            #n=7;
            async get(){const value=()=>this.#n; await 1; this.#n++; console.log(value());}
        }
        new A().get(); void 0;
    """, "8"),
    "await-thenable": ("""
        async function run(){
            console.log(await {then(resolve){resolve(11);}});
            try {await {then(r,j){j(2);r(3);}};}catch(e){console.log(e);}
        }
        run(); void 0;
    """, "11\n2"),
    "promise-order": ("""
        let trace='';
        const t={get then(){trace+='g';return function(r){trace+=this===t?'t':'?';r(7);};}};
        Promise.resolve(t).then(v=>console.log(trace,v));
        trace+='s';
        Promise.resolve(0).then(()=>{trace+='p';}); void 0;
    """, "gstp 7"),
    "promise-throw": ("""
        const obj={get then(){throw 'getter';}};
        Promise.resolve(obj).catch(x=>console.log(x));
        Promise.resolve({then(){throw 'callback';}}).catch(x=>console.log(x));
        console.log('queued');
    """, "queued\ngetter\ncallback"),
    "promise-first": ("""
        new Promise((r,j)=>{
            r({then(f,g){f({then(h){h(8);}});g(3);throw 'late';}});
            j(2);
            throw 1;
        }).then(x=>console.log('ok',x),x=>console.log('fail',x)); void 0;
    """, "ok 8"),
    "promise-resolvers": ("""
        let ok,no;
        Promise.resolve({then(r,j){ok=r;no=j;}}).then(x=>console.log('ok',x),x=>console.log('fail',x));
        Promise.resolve().then(()=>{
            for(let i=0;i<12000;i++){let a={i};}
            no(6);ok(7);
        }); void 0;
    """, "fail 6"),
    "promise-cycle": ("""
        let resolve;
        const p=new Promise(f=>resolve=f);
        resolve(p);
        p.catch(e=>console.log(e.name)); void 0;
    """, "TypeError"),
    "promise-adopt": ("""
        let s='';
        const p=new Promise((r,j)=>{r(Promise.resolve(4));j(5);});
        p.then(x=>console.log(s,x),x=>console.log('error',x));
        Promise.resolve().then(()=>{s+='a';}).then(()=>{s+='b';}); void 0;
    """, "ab 4"),
    "promise-join": ("""
        const t={then(r){r(12);}};
        Promise.all([t,3,Promise.resolve(0).then(()=>t)]).then(a=>console.log(a.join(',')));
        Promise.race([t,3]).then(x=>console.log(x)); void 0;
    """, "3\n12,3,12"),
    "promise-join-gc": ("""
        const t={get then(){for(let i=0;i<10000;i++){let x={i};}return r=>r(3);}};
        Promise.all([1,t,4,t]).then(a=>console.log(a.join(','))); void 0;
    """, "1,3,4,3"),
    "promise-finally": ("""
        Promise.resolve(1).finally(()=>({then(r,j){j(9);}}))
            .then(x=>console.log('ok',x),x=>console.log('fail',x)); void 0;
    """, "fail 9"),
    "array-prototype": ("""
        console.log(Array.prototype.at.call({0:'X',length:1},-1));
        console.log([1,2].at(-1));
    """, "X\n2"),
    "sparse-array": ("""
        const a=[,undefined,null,3];
        console.log(0 in a,1 in a,a[0]===undefined,Object.hasOwn(a,0),Object.keys(a).join(','),a.length);
        console.log(JSON.stringify(a),a.map(x=>1).join(','),a.includes(undefined),a.indexOf(undefined));
        const b=JSON.parse('[1,2,3]',(k,v)=>k==='1'?undefined:v);
        console.log(1 in b,Object.hasOwn(b,1),Object.keys(b).join(','),JSON.stringify(b));
        const c=[,3,,4], indexes=[];
        c.forEach((v,k)=>indexes.push(k));
        console.log(indexes.join(','),c.reduce((a,b)=>a+b),c.filter(x=>true).length,c.slice().map(x=>2).join(','));
        const d=new Array(2);
        d[4]=7; d['1']=3; delete d['1']; console.log(1 in d,4 in d,d.length,Object.keys(d).join(','));
        d.length=2;d.length=6;console.log(4 in d, d[4]===undefined);
    """, 'false true true false 1,2,3 4\n[null,null,null,3] ,1,1,1 true 1\n'
         'false false 0,2 [1,null,3]\n1,3 7 2 ,2,,2\nfalse true 5 4\nfalse true'),
    "array-fill-slice-ranges": ("""
        const a=[0,1,2,3,4];
        let trace='';
        const p={valueOf(){trace+='p';return 1.9;}};
        a.fill(7,p,-1);
        console.log(a.join(),a.slice(-4,p).length,trace);
        const b=[]; b[4294967294]=9;
        const tail=b.slice(-3);
        console.log(tail.length,0 in tail,tail[2]);
        b.fill(3,-2);console.log(b[4294967293],b[4294967294],b.length);
        try{a.slice(1n);}catch(e){console.log(e.name);}
        const t=new Uint8Array(4);
        let calls=0;t.fill({valueOf(){calls++;return 8;}},1,-1);
        console.log(t[0],t[1],t[2],t[3],calls);
    """, "0,7,7,7,4 0 pp\n3 false 9\n3 3 4294967295\nTypeError\n0 8 8 0 1"),
    "sparse-u32": ("""
        const a=[1,,3], end=4294967294;
        a[end]={v:7}; a[70000]=4; a[4294967295]=5;
        function len(t) { return t.length; }
        for(let i=0; i<2000; i++) if(len(a)!==4294967295) throw 'length';
        console.log(a.length,a[end].v,a[1],Object.keys(a).join(','));
        console.log(a.indexOf(4,69999),a.indexOf(a[end],end-1));
        a.length=4; a.length=4294967295;
        console.log(a[end],a.length,a[4294967295],Object.keys(a).join(','));
        Object.defineProperty(a,'4294967294',{value:8});
        console.log(Reflect.defineProperty(a,'length',{value:2}),a.length,a[end]);
    """, '4294967295 7 undefined 0,2,70000,4294967294,4294967295\n70000 4294967294\n'
         'undefined 4294967295 5 0,2,4294967295\nfalse 4294967295 8'),
    "with-scope": ("let n=0;with({k:6}){n=k;}console.log(n);", "6"),
    "with-closure": ("""
        function capture(x,o) {
            with(o) {
                let y=2;
                return function(){x+=y;return x;};
            }
        }
        const o={x:4,y:9},f=capture(10,o);
        console.log(f(),o.x);
        o[Symbol.unscopables]={x:true};
        console.log(f(),o.x);
        o[Symbol.unscopables].x=false;
        console.log(f(),o.x);
        const r={v:7,read(){return this.v;}};
        with(r){ console.log(read()); delete v; }
        console.log(r.v);
        try{with(null){throw 0;}}catch(e){console.log(e instanceof TypeError);}
    """, '6 6\n12 6\n8 8\n7\nundefined\ntrue'),
    "sparse-hot": ("""
        const a=[,1];
        function read(t,k){return t[k];}
        function mul(x,y){return x*y;}
        let n=0;
        for(let i=0;i<10000;i++) {
            if(read(a,i&1)===undefined)n++;
            if(1/mul(0,-2)<0)n++;
        }
        console.log(n);
    """, '15000'),
    "json-subnormal": ("""
        console.log(JSON.stringify(JSON.parse('[5e-324,3e-323,1e-320,1.002e-310,1.0000000000000002]')));
    """, '[5e-324,3e-323,1e-320,1.002e-310,1.0000000000000002]'),
    "operator-coercion-order": ("""
        let trace="";
        const a={[Symbol.toPrimitive](hint){trace+=hint+"a";return 3n;}};
        const b={[Symbol.toPrimitive](hint){trace+=hint+"b";return 2n;}};
        console.log(a+b,a*b,a==3,trace);
        try{console.log(a&1);}catch(e){console.log(e.name);}
        try{console.log(Symbol("x")+"");}catch(e){console.log(e.name);}
    """, "5n 6n true defaultadefaultbnumberanumberbdefaulta\nTypeError\nTypeError"),
    "bigint-coercion": ("""
        for(const f of [()=>[1,2].at(1n),()=>'hi'.at(1n),()=>'hi'.slice(0,1n),
                        ()=>Math.abs(1n),()=>Math.round(1n),()=>Math.floor(1n)]) {
            try { console.log(f()); } catch(e){console.log(e.name);}
        }
    """, "TypeError\n"*5 + "TypeError"),
    "bigint": ("""
        const v = 9007199254740993n;
        console.log(typeof v, v-9007199254740992n === 1n);
        console.log(String(18446744073709551616n+2n));
        console.log(typeof BigInt("23"), BigInt("23")===23n);
        try { const x = 1n+1; console.log(x); } catch(e) { console.log(e.name); }
        try { JSON.stringify({x:1n}); } catch(e) { console.log(e.name); }
    """, "bigint true\n18446744073709551618\nbigint true\nTypeError\nTypeError"),
    "numbers": ("""
        console.log(1/-0, Object.is(-0,0), Object.is(0/0,0/0));
        console.log(JSON.stringify([-0,1e-7,1.123e-5,1e-6,1e20,1e21]));
        console.log(1234567890123456789012345678901234567890123456789012345678901234567890e-69 < 2);
    """, "-Infinity false true\n[0,1e-7,0.00001123,0.000001,100000000000000000000,1e+21]\ntrue"),
    "bigint-arithmetic": ("""
        const a=0x1_0000_0000_0000_0001n, b=-23n;
        console.log(String(a*b),String(a/b),String(a%b),String(b**9n));
        console.log(String(b>>3n),String(~a),String(b^a),(a<<64n).toString(16));
        console.log(a==BigInt('18446744073709551617'),a>18446744073709551616,a===a+0n);
        let i=-1n; console.log(String(i++),String(++i),String(--i),Boolean(i));
        console.log(String(BigInt('  00123  ')), String(BigInt('\u00a0123\u00a0')));
        console.log(String(BigInt.asIntN(64,-1n)),String(BigInt.asUintN(64,-2n)));
    """, "-424275113695319687191 -802032351030850070 7 -1801152661463\n"
         "-3 -18446744073709551618 -18446744073709551640 100000000000000010000000000000000\n"
         "true true true\n-1 1 0 false\n123 123\n-1 18446744073709551614"),
    "bigint-exceptions": ("""
        try { new BigInt(0); } catch(e) { console.log(e.name); }
        try { console.log(+1n); } catch(e) { console.log(e.name); }
        try { console.log(1n-1); } catch(e) { console.log(e.name); }
        try { console.log(1n>>>2n); } catch(e) { console.log(e.name); }
        try { console.log(Math.sqrt(1n)); } catch(e) { console.log(e.name); }
        try { console.log(BigInt('10n')); } catch(e) { console.log(e.name); }
        try { console.log(1n/0n); } catch(e) { console.log(e.name); }
        try { console.log(2n**-1n); } catch(e) { console.log(e.name); }
        try { console.log(BigInt(1.5)); } catch(e) { console.log(e.name); }
    """, "TypeError\n"*5 + "SyntaxError\nRangeError\nRangeError\nRangeError"),
    "bigint-typed": ("""
        const a=new BigInt64Array([0xFFFFFFFFFFFFFFFFn,0x8000000000000000n]);
        const b=new BigUint64Array(1); b[0]=-1n;
        console.log(String(a[0]), String(a[1]), typeof a[1], String(b[0]));
        try { a[1]=0; } catch(e) { console.log(e.name); }
        try { new Uint8Array(1)[0]=1n; } catch(e) { console.log(e.name); }
    """, "-1 -9223372036854775808 bigint 18446744073709551615\nTypeError\nTypeError"),
    "bigint-hot": ("""
        function choose(a,b) { return a && a===b ? 1 : 0; }
        let n=0, x=18446744073709551616n;
        const a=[x], obj={v:-x}, m=new Map(); m.set(x,'ok');
        for (let i=0;i<12000;i++) {
            x=x+1n-1n;
            n+=choose(a[0],x)+choose(0n,0n);
        }
        console.log(n,m.get(x),x===-obj.v);
    """, "12000 ok true"),
    "bigint-power": ("""
        console.log(2n**128n===1n<<128n, (-8n)**11n===-(1n<<33n), (-1n)**100000000001n===-1n);
        console.log(1/((-2147483647-1)%-1));
    """, "true true true\n-Infinity"),
    "invalid-number-strict-zero": ("'use strict'; const n=08;", None),
    "invalid-number-exp": ("const n=1e+;", None),
    "invalid-number-separator": ("const n=1.2_e3;", None),
    "invalid-number-prefix": ("const n=0o_777;", None),
    "invalid-number-adjacent": ("const n=1in {};", None),
    "invalid-covered-private-delete": ("class C {#x;f(){delete ((this.#x));}}", None),
    "invalid-delete-target": ("delete obj.prop = 1;", None),
    "invalid-method-super-call": ("class C extends Object { m(){super();} }", None),
    "invalid-rest-trailing": ("class C {f(...rest,){}}", None),
    "bigint-leading-zero": ("const x=012n;", None),
    "bigint-invalid-base": ("const x=0b12n;", None),
    "bigint-invalid-separator": ("const x=2__3n;", None),
    "bigint-invalid-float": ("const x=2.5n;", None),
    "bindings": ("""
        let [x]=[1]; let {y}={y:2}; function change(){x=7; y=9;} change();
        console.log(x,y);
        function f() { let n=2; const g=()=>n; try{throw 1;}catch(e){n=4;}return g(); }
        console.log(f());
        class A{} A=1;console.log(A);
        const a=[];for(const i of [1,2,3]){a.push(()=>i);}
        console.log(a[0](),a[1](),a[2]());
    """, "7 9\n4\n1\n1 2 3"),
    "tdz-patterns": ("""
        const x=3, a=[1];
        try { for(let x=x;x<5;x++) console.log(x); } catch(e){console.log(e.name);}
        try { for(let a of a)console.log(a); } catch(e){console.log(e.name);}
        try { let [x=x]=[]; console.log(x); } catch(e){console.log(e.name);}
        try { let {x=x}={}; console.log(x); } catch(e){console.log(e.name);}
        try { switch(0){case 0:console.log(x);break;case 1:let x;} } catch(e){console.log(e.name);}
        try { console.log(later()); } catch(e){console.log(e.name);}
        function later(){return typeof value;} const value=3; console.log(later());
    """, "ReferenceError\n"*6 + "number"),
    "assignment-values": ("""
        function update(p) {
            for (let i=0;i<20000;i++) {
                p.x += 1;
                if (i%2) p.y += 2;
            }
            const before=p.x++;
            return [before, p.x, (p.y+=3), p.y, p.x && (p.z=p.x+p.y)].join(',');
        }
        console.log(update({x:0,y:0}));
        let value=0;
        const frozen=Object.freeze({set x(v){value=v;}});
        frozen.x=42;
        console.log(value);
    """, "20000,20001,20003,20003,40004\n42"),
    "strict-property": ("""
        'use strict';
        const o=Object.freeze({x:1});
        try { o.x=9; } catch(e){console.log(e.name);}
        try { o['y']=4; } catch(e){console.log(e.name);}
        try { delete o.x; } catch(e){console.log(e.name);}
        console.log(o.x,typeof o.y,delete o.absent);
    """, "TypeError\nTypeError\nTypeError\n1 undefined true"),
    "param-defaults": ("""
        function self(a=a){return a;}
        function later(a=b,b=2){return a+b;}
        function closure(a=()=>b,b=8){return a();}
        function pattern({x},y=x){return x+y;}
        function shadow({shadow}){return shadow;}
        try{console.log(self());}catch(e){console.log(e.name);}
        try{console.log(later(undefined,4));}catch(e){console.log(e.name);}
        console.log(closure(),pattern({x:2}),shadow({shadow:3}));
    """, 'ReferenceError\nReferenceError\n8 4 3'),
    "duplicate-pattern": ("function f({x},x){}", None),
    "duplicate-nested-pattern": ("function f({y:x},[x]){}", None),
    "strict-param": ('function f(x,x){"use strict";}', None),
    "strict-binding": ('"use strict";let eval;', None),
    "strict-nonsimple": ('function f(x=1){"use strict";}', None),
    "const-for": ('for(const n;n<1;){break;}', None),
    "own": ("""
        class A {#x=1;has(o){return #x in o;}}
        const a=new A(); const obj=Object.create(a); console.log(a.has(obj));
        console.log(Object.hasOwn('😀',1), Object.hasOwn([1],'length'));
        try { Object.hasOwn(null,'x'); } catch(e) { console.log(e.name); }
    """, "false\ntrue true\nTypeError"),
    "const": ("""
        const n = 1;
        try { n = 2; } catch(e) { console.log(e.name); }
        function change() { n++; }
        try { change(); } catch(e) { console.log(e.name); }
        console.log(n);
    """, "TypeError\nTypeError\n1"),
    "tdz": ("""
        const x = 1;
        try { console.log(x); let x=2; } catch(e) { console.log(e.name); }
        function f() { const y=x; let x=2; return y; }
        try { f(); } catch(e) { console.log(e.name); }
        try { let v=v; } catch(e) { console.log(e.name); }
        try { console.log(typeof z); let z; } catch(e) { console.log(e.name); }
        console.log(typeof absent);
    """, "ReferenceError\nReferenceError\nReferenceError\nReferenceError\nundefined"),
    "strict-global": ("""
        'use strict';
        try { madeUpName = 1; } catch(e) { console.log(e.name); }
        console.log(typeof madeUpName);
    """, "ReferenceError\nundefined"),
    "error-cause": ("""
        const c={id:7};
        for (const E of [Error,RangeError,TypeError,ReferenceError,URIError,EvalError,SyntaxError]) {
            const e=E(42,{cause:c});
            console.log(e.name,typeof e.message,e.message,e.cause===c,e instanceof E,e instanceof Error);
        }
        const e=new Error('bad',{cause:c});
        console.log(Object.keys(e).length,JSON.stringify(e));
        const d=Object.getOwnPropertyDescriptor(e,'cause');
        console.log(d.value===c,d.enumerable,d.writable,d.configurable);
    """, "\n".join(f"{name} string 42 true true true" for name in (
        "Error","RangeError","TypeError","ReferenceError","URIError","EvalError","SyntaxError"
    )) + "\n0 {}\ntrue false true true"),
    "error-options": ("""
        for (const options of [{},{cause:undefined},{cause:null},null,19]) {
            const e=Error(undefined,options);
            console.log(Object.hasOwn(e,'cause'),Object.hasOwn(e,'message'),e.cause);
        }
        const e=Error('x',Object.create({cause:42}));
        console.log(e.cause,Object.hasOwn(e,'cause'),delete e.cause,Object.hasOwn(e,'cause'));
        function opts(){} opts.cause=9;
        const arr=[]; arr.cause=8;
        console.log(Error('',opts).cause,Error('',arr).cause);
    """, "false false undefined\ntrue false undefined\ntrue false null\nfalse false undefined\n"
         "false false undefined\n42 true true false\n9 8"),
    "error-order": ("""
        let n=0;
        const e=Error({toString(){n++;return 'msg';}},{get cause(){return ++n;}});
        console.log(e.message,e.cause,n);
        try{new Error('fail',{get cause(){throw 123;}})}catch(err){console.log(err);}
        try{new Error(Symbol(),{get cause(){n++;}})}catch(err){console.log(err.name,n);}
        function f(Error){return Error(1);}
        console.log(f(x=>x+1));
    """, "msg 2 2\n123\nTypeError 2\n2"),
    "error-derived": ("""
        class Fault extends TypeError{constructor(n){super('fault',{cause:n});this.id=3;}}
        const f=new Fault(22);
        console.log(f.name,f.message,f.cause,f.id,Object.keys(f).join(),f instanceof Fault,f instanceof TypeError);
        class Group extends AggregateError {extra=2;}
        const a=[1,2];
        const e=new Group(...[a,'hi',{cause:7}]);
        a[0]=3;
        console.log(e.cause,e.message,e.errors.join(),e.errors===a,e.extra,e instanceof AggregateError);
    """, "TypeError fault 22 3 id true true\n7 hi 1,2 false 2 true"),
    "aggregate-iterator": ("""
        let order=[];
        function* errors(){order.push('iterate');yield 1;yield 2;}
        const e=AggregateError(errors(),'bad',{get cause(){order.push('cause');return 9;}});
        console.log(order.join(),e.cause,e.errors.join(),Object.keys(e).length);
        try{new AggregateError({});}catch(e){console.log(e.name);}
        try{new AggregateError({[Symbol.iterator](){return {next(){return 4;}}}});}
        catch(e){console.log(e.name);}
    """, "cause,iterate 9 1,2 0\nTypeError\nTypeError"),
    "symbol-registry": ("""
        const a=Symbol('a'), b=Symbol.for('a');
        console.log(a===Symbol('a'),b===Symbol.for('a'),Symbol.keyFor(a),Symbol.keyFor(b),Symbol.keyFor(Symbol.iterator));
        const s=Symbol('A😀');
        console.log(s.description,s.toString(),String(s),Symbol().description,Symbol.iterator.description,typeof Symbol.matchAll);
        try{new Symbol('bad');}catch(e){console.log(e.name);}
    """, "false true undefined a undefined\nA😀 Symbol(A😀) Symbol(A😀) undefined Symbol.iterator symbol\nTypeError"),
    "reflect-keys": ("""
        class Holder { #hidden=5; }
        const s=Symbol('tag'),t=Symbol('tag'),o=new Holder();
        o[s]=3;o.x=2;o[t]=4;o[1]=9;
        const k=Reflect.ownKeys(o);
        console.log(Object.keys(o).join(),k.length,k[2]===s,k[3]===t,Object.hasOwn(o,t));
        const a=[10];a[s]=3;a.x=4;
        const names=Reflect.ownKeys(a);
        console.log(names.length,names[0],names[1],names[2],names[3]===s,Object.hasOwn(a,s),a[s]);
        const p={};
        Object.defineProperty(p,s,{value:5,writable:true,enumerable:true});
        p[s]=6;
        console.log(p[s],Object.hasOwn(p,s),Object.getOwnPropertySymbols(p)[0]===s,Object.getOwnPropertyNames(p).length);
    """, "1,x 4 true true true\n4 0 length x true true 3\n6 true true 0"),
    "descriptor-checks": ("""
        const o={};
        for (const d of [{value:2,get:undefined},{set:0},{get:{}}]) {
            try{Object.defineProperty(o,'x',d)}catch(e){console.log(e.name)}
        }
        console.log(Object.hasOwn(o,'x'));
        Object.defineProperty(o,'a',{value:1});o.a=42;
        try{Object.defineProperty(o,'a',{value:2})}catch(e){console.log(e.name)}
        console.log(o.a,Reflect.defineProperty(o,'a',{value:3}),o.a);
        console.log(Reflect.defineProperty(o,'a',{value:1}));
    """, "TypeError\nTypeError\nTypeError\nfalse\nTypeError\n1 false 1\ntrue"),
    "descriptor-order": ("""
        const a=[], o={}, d={
            get enumerable(){a.push('e');return true;},
            get value(){a.push('v');return 4;},
            get writable(){a.push('w');return true;},
            get configurable(){a.push('c');return true;}
        };
        Object.defineProperty(o,'key',d);
        console.log(a.join(''),JSON.stringify(Object.getOwnPropertyDescriptor(o,'key')));
        let x=4;
        Object.defineProperty(o,'a',{get(){return x;},set(v){x=v;},configurable:true});
        o.a=5;
        const desc=Object.getOwnPropertyDescriptor(o,'a');
        console.log(o.a,typeof desc.get,typeof desc.set,desc.enumerable,desc.configurable);
        Object.defineProperty(o,'a',{value:0,enumerable:true});
        console.log(o.a,Object.keys(o).join());
    """, 'ecvw {"value":4,"writable":true,"enumerable":true,"configurable":true}\n'
         '5 function function false true\n0 key,a'),
    "string-replace-all": ("""
        console.log('中😀x👏'.replaceAll('😀',(s,i)=>i));
        console.log('aXbXc'.replaceAll('X','[$$][$&]'));
        console.log(JSON.stringify('😀'.replaceAll('','-')));
        console.log('aa'.replaceAll('a','a').length,'abc'.replace('b','$$'));
    """, "中1x👏\na[$][X]b[$][X]c\n\"-\\ud83d-\\ude00-\"\n2 a$c"),
    "generator-start": ("""
        let k=0;
        function* f(x=++k){ k+=2; yield x; return k; }
        const it=f();
        console.log(k,JSON.stringify(it.next(10)),k,JSON.stringify(it.next()));
        console.log(it.next().done,it[Symbol.iterator]()===it);
        function* untouched(){console.log('entered');yield 1;}
        const a=untouched(),b=untouched();
        console.log(JSON.stringify(a.return('x')),a.next().done);
        try{b.throw('boom')}catch(e){console.log(e,b.next().done);}
    """, '1 {"value":1,"done":false} 3 {"value":3,"done":true}\ntrue true\n'
         '{"value":"x","done":true} true\nboom true'),
    "generator-send": ("""
        function* g(a,...args) {
            const x=yield a;
            const y=yield x+args.length;
            return [x,y,arguments.length];
        }
        const it=g(3,4,6);
        console.log(it.next(100).value,it.next(5).value,JSON.stringify(it.next(7)));
        function* lazy(i){let x=i;yield (p)=>x+=p;yield x;return ()=>x;}
        const next=lazy(4),fn=next.next().value;
        console.log(fn(2),next.next().value,fn(1),next.next().value());
    """, '3 7 {"value":[5,7,3],"done":true}\n6 6 7 7'),
    "generator-reentry": ("""
        let it;
        function* f(){try{it.next()}catch(e){yield e.name}yield 2;}
        it=f();
        console.log(it.next().value,it.next().value);
        try{new f()}catch(e){console.log(e.name)}
        try{const n=it.next;n()}catch(e){console.log(e.name)}
    """, "TypeError 2\nTypeError\nTypeError"),
    "generator-finally": ("""
        function* g(){try{try{yield 'a';}finally{yield 'b'}}finally{yield 'c'}}
        const it=g();
        console.log(it.next().value,it.return(9).value,it.next().value,JSON.stringify(it.next()));
        function* h(){
            try{try{throw 1;}catch(e){yield e;throw 2;}finally{yield 3;}}
            catch(e){return e;}
        }
        const inner=h();
        console.log(inner.next().value,inner.next().value,JSON.stringify(inner.next()));
    """, 'a b c {"value":9,"done":true}\n1 3 {"value":2,"done":true}'),
    "generator-delegate": ("""
        function* a(){const x=yield 'hi';return x+1;}
        function* b(){const n=yield* a();yield n+1;return n*2;}
        const it=b();
        console.log(it.next().value,it.next(5).value,JSON.stringify(it.next()));
        function* c(){try{yield 1}catch(e){yield e}return 2;}
        function* d(){return yield* c();}
        const s=d();
        console.log(s.next().value,s.throw(4).value,JSON.stringify(s.next()));
    """, 'hi 7 {"value":12,"done":true}\n1 4 {"value":2,"done":true}'),
    "generator-delegate-return": ("""
        function* a(){try{yield 1}finally{yield 2}}
        function* b(){try{yield* a();yield 4}finally{yield 3}}
        const it=b();
        console.log(it.next().value,it.return(5).value,it.next().value,it.next().value,it.next().done);
        function* g(){try{yield* [1,2];yield 3}finally{console.log('closed')}}
        const s=g();
        console.log(s.next().value,JSON.stringify(s.return(9)),s.next().done);
    """, '1 2 4 3 true\nclosed\n1 {"value":9,"done":true} true'),
    "generator-delegate-throw": ("""
        function* g(){
            try{yield* {
                [Symbol.iterator](){return this;},
                next(){return {value:1};},
                return(){console.log('closed');return {};}
            }}catch(e){yield e.name;}
        }
        const it=g();
        console.log(it.next().value,it.throw(9).value);
    """, "closed\n1 TypeError"),
    "generator-methods": ("""
        const o={x:2,*g(a=3){yield a+this.x;},*[Symbol.iterator](){yield* this.g();}};
        class G{
            constructor(n){this.n=n;}
            *f(){yield this.n;return this.n+1;}
            static *g(){yield* '😀y';}
        }
        const it=new G(3).f();
        console.log([...o].join(),it.next().value,it.next().value,[...G.g()].join());
    """, "5 3 4 😀,y"),
    "generator-line": ("""
        function* f(){
            yield
            3;
            yield;
            return 4;
        }
        const it=f();
        console.log(it.next().value,it.next().value,it.next().value,it.next().done);
    """, "undefined undefined 4 true"),
    "yield-outside": ("function f(){yield 1;}", None),
    "yield-parameter": ("function* g(x=yield 1){}", None),
    "yield-star-empty": ("function* g(){yield*;}", None),
    "resource-unwind": ("""
        function run() {
            const log=[];
            function obj(s){return {[Symbol.dispose](){log.push(s);}};}
            function ret(){using a=obj('a'),b=obj('b');return 7;}
            log.push(ret());
            for(using x=obj('c');;){break;}
            for(using x of [obj('d'),obj('e')]){if(log.length===4)continue;break;}
            try{using x={[Symbol.dispose](){throw 'outer';}};throw 'inner';}
            catch(e){log.push(e.name,e.error,e.suppressed);}
            console.log(log.join('|'));
        }
        run();
        async function work() {
            await using x={[Symbol.dispose](){console.log('sync');}};
            await using y={[Symbol.asyncDispose](){return Promise.resolve().then(()=>console.log('async'));}};
            console.log('body');
        }
        void work().then(()=>console.log('done'));
    """, "b|a|7|c|d|e|SuppressedError|outer|inner\nbody\nasync\nsync\ndone"),
    "resource-duplicate": ("for(using x of []){var x;}", None),
    "resource-unbraced": ("if(true) using x=null;", None),
    "nested-label-function": ("outer: inner: function f(){} console.log(f());", "undefined"),
    "invalid-loop-label-function": ("while(false) label: function f(){}", None),
    "invalid-loop-decl": ("for(;false;)function f(){}", None),
    "invalid-let-yield": ("function* f(){let\nyield 0;}", None),
    "iterable-pattern": ("""
        let log="";
        const values={
          [Symbol.iterator](){return this;},
          next(){log+="n";return {value:7};},
          return(){log+="r";return {};}
        };
        let [,a]=values; let []=values;
        const [s,...t]="😀ab";
        console.log(a,log,s,t.join());
        const [[x,y]=[3,4],{k:z=9}={}]=[];
        console.log(x+y+z);
        for(var [i,j,k]=[1,2,3];i<2;i++)console.log(i,j,k);
    """, "7 nnrr 😀 a,b\n16\n1 2 3"),
    "pattern-abrupt": ("""
        let closed=0;
        const it={
          [Symbol.iterator](){return this;},
          next(){return {value:undefined};},
          return(){closed++;throw 'return';}
        };
        function fail(){throw 'init';}
        try{let [x=fail()]=it;}catch(e){console.log(e,closed);}
        it.next=()=>({get value(){throw 'value';}});
        try{let [x]=it;}catch(e){console.log(e,closed);}
        it.next=()=>({value:3});
        try{let [,]=it;}catch(e){console.log(e,closed);}
        function* g(){[{}[yield 'ref']]=it;}
        const h=g();console.log(h.next().value);
        try{h.return(0);}catch(e){console.log(e,closed);}
    """, "init 1\nvalue 1\nreturn 2\nref\nreturn 3"),
    "object-rest-key": ("""
        let log="", target={};
        const s=Symbol("skip"),t=Symbol("copy");
        const key={[Symbol.toPrimitive](){log+="k";return s;}};
        const o={get [s](){log+="g";return 2;},get x(){log+="x";delete o.y;return 3;},y:5,[t]:7};
        function ref(){log+="r";return "a";}
        ({[key]:target[ref()],...target.more}=o);
        console.log(log,target.a,target.more[s],target.more.x,target.more.y,target.more[t]);
        const {0:first,...tail}="abc";
        console.log(first,tail[0],tail[1],tail[2]);
        try{const {[ref()]:q}=null;}catch(e){console.log(e.name,log);}
    """, "krgx 2 undefined 3 undefined 7\na undefined b c\nTypeError krgx"),
    "spread-descriptors": ("""
        let log="";
        const src={get a(){log+="a";return 4;},get b(){log+="b";return 5;}};
        const dst={set a(v){log+="bad";},...src};
        dst.a++;
        console.log(log,dst.a,dst.b);
        const {1n:b, 2.5:c, ...tail}={1n:8,2.5:9,k:7};
        console.log(b,c,tail[1],tail.k);
    """, "ab 5 5\n8 9 undefined 7"),
    "identifier-spellings": (r"""
        class A { #\u0078=3; \u0061(){return this.#x;} }
        let {br\u0065ak:q}={break:42};
        let \u{10400}=7;
        console.log(new A().a(),q,𐐀);
    """, "3 42 7"),
    "private-field-list": (
        "const shared={};class A{constructor(){return shared;}}class B extends A{" +
        "".join(f"#f{i};" for i in range(300)) +
        "}console.log(new B()===shared);try{new B();}catch(e){console.log(e.name);}",
        "true\nTypeError"),
    "private-list-duplicate": ("class C{" + "".join(f"#f{i};" for i in range(300)) + r"#\u00661;}", None),
    "escaped-keyword": (r"let \u0069f=3;", None),
    "escaped-surrogate": (r"let \u{D800}=3;", None),
    "rest-optional-comma": ("const {x,...y,}={};", None),
    "missing-separator": ("let x=1 let y=2;", None),
    "throw-newline": ("function g(){throw\n 3;}", None),
    "relational-hooks": ("""
        let log="";
        const a={valueOf(){log+="a";return 3;}},b={valueOf(){log+="b";return 2;}};
        console.log(a>b,a>=b,log);
        function f(n){let j=0;for(let i=0;i<n;i++)j++;return j;}
        console.log(f(b),log);
        function g(){const t=()=>arguments;[arguments]=[5];return t();}
        console.log(g());
    """, "true true abab\n2 ababbbb\n5"),
    "iterator-break": ("""
        let a=[];
        function* g(){try{a.push('a');yield 1;a.push('bad');yield 2;}finally{a.push('closed');}}
        for(const x of g()){a.push(x);break;}
        console.log(a.join());
        function f(){for(const x of g())return x;}
        console.log(f(),a.join());
        const b=[1,2],out=[];
        for(const x of b){out.push(x);if(x===1)b.push(3);}
        console.log(out.join());
    """, "a,1,closed\n1 a,1,closed,a,closed\n1,2,3"),
    "iterator-throw": ("""
        function* g(){try{yield 2;}finally{throw 'secondary';}}
        try{for(const x of g())throw 'primary';}catch(e){console.log(e);}
        try{for(const x of g())break;}catch(e){console.log(e);}
        for(const o of [null,{},1,{[Symbol.iterator](){return {next(){return 0;}}}}]){
            try{for(const x of o){}}catch(e){console.log(e.name);}
        }
    """, "primary\nsecondary\nTypeError\nTypeError\nTypeError\nTypeError"),
    "iterator-jump": ("""
        function* g(n){try{yield 1;yield 2;}finally{console.log(n);}}
        outer: for(const x of g('outer')){
            for(const y of g('inner')){if(x===1)continue outer;break outer;}
        }
        function f(){
            for(let i=0;i<5;i++){try{if(i===2)break;continue;}finally{console.log(i);}}
            try{throw 1;}catch(e){return 6;}finally{console.log('done');}
        }
        console.log(f());
    """, "inner\ninner\nouter\n0\n1\n2\ndone\n6"),
    "iterator-next": ("""
        let n=0;
        const it={
            [Symbol.iterator](){return this;},
            get next(){n++;return function(){return {value:n++,done:n>5};};},
            return(){console.log('close',arguments.length);return {};}
        };
        for(const x of it){console.log(x);if(x>2)break;}
        console.log(n);
    """, "1\n2\n3\nclose 0\n4"),
    "async-generator-queue": ("""
        async function* g(){
            const a=yield Promise.resolve(1);
            yield await Promise.resolve(a+1);
            return 3;
        }
        const it=g();
        console.log(it[Symbol.asyncIterator]()===it);
        Promise.all([it.next(),it.next(5),it.next(),it.next()]).then(a=>{
            console.log(a[0].value,a[1].value,a[2].value,a[2].done,a[3].done);
        });
        void 0;
    """, "true\n1 6 3 true true"),
    "async-generator-order": ("""
        const log=[];
        async function* g(){log.push('a');yield 1;log.push('b');yield 2;log.push('c');}
        const it=g();
        log.push('s');
        it.next().then(x=>log.push(x.value));
        log.push('t');
        it.next().then(x=>log.push(x.value));
        it.next().then(x=>console.log(log.join()));
        void 0;
    """, "s,a,t,b,1,c,2"),
    "async-generator-reject": ("""
        async function* g(){
            try{yield Promise.reject('x');}
            catch(e){yield e;yield 2;}finally{yield 3;}
        }
        const it=g();
        Promise.all([it.next(),it.return(Promise.resolve(9)),it.next(),it.next()]).then(a=>{
            console.log(a[0].value,a[1].value,a[2].value,a[2].done,a[3].done);
        });
        void 0;
    """, "x 3 9 true true"),
    "async-generator-throw": ("""
        async function* g(){
            let n=yield await Promise.resolve(2);
            try{yield n;yield 3;}catch(e){yield e;}
        }
        async function t(){
            const it=g();
            console.log((await it.next()).value,(await it.next(5)).value,
                        (await it.throw(9)).value,(await it.next()).done);
        }
        t();void 0;
    """, "2 5 9 true"),
    "async-generator-delegate": ("""
        async function* g(){yield* [Promise.resolve(3),'ab'];return 7;}
        async function* h(){return yield* g();}
        async function f(){
            const it=h();
            console.log((await it.next()).value,(await it.next()).value,JSON.stringify(await it.next()));
        }
        f();void 0;
    """, '3 ab {"value":7,"done":true}'),
    "for-await-close": ("""
        async function* g(){
            try{yield 1;yield Promise.resolve(2);yield 3;}
            finally{await 0;console.log('done');}
        }
        async function f(){
            for await(const n of g()){console.log(n);if(n===2)break;}
            for await(const n of [Promise.resolve('ok'),4])console.log(n);
        }
        f();void 0;
    """, "1\n2\ndone\nok\n4"),
    "iterator-prototypes": ("""
        function* g(){yield 3;}
        const it=g();
        console.log(Reflect.ownKeys(it).length,Object.hasOwn(it,'next'),Object.keys(g.prototype).length,it instanceof g);
        g.prototype.next=()=>({value:8});
        console.log(it.next().value);
    """, "0 false 0 true\n8"),
    "array-from-close": ("""
        let log=[];
        function* f(){try{log.push(1);yield 3;log.push(2);yield 4;}finally{log.push(9);}}
        try{Array.from(f(),x=>{log.push(x);throw 'bad';});}catch(e){log.push(e);}
        console.log(log.join(),Array.from({0:'a',length:2}).join(':'));
        const a=[1,2];
        a[Symbol.iterator]=function*(){yield 4;};
        console.log([...a].join(),Array.from(a).join(),new AggregateError(a).errors.join());
        for(const x of [undefined,null,1,{},true]){
            try{console.log([...x].length);}catch(e){console.log(e.name);}
        }
    """, "1,3,9,bad a:\n4 4 4\nTypeError\nTypeError\nTypeError\nTypeError\nTypeError"),
    "array-from-long": ("""
        let n=0;
        const a={[Symbol.iterator](){return this;},next(){n++;return {value:1,done:n>100001};}};
        console.log(Array.from(a).length,n);
    """, "100001 100002"),
    "array-data-descriptor": ("""
        const a=[2,4];
        Object.defineProperty(a,'0',{value:9,writable:false,enumerable:false});
        a[0]=1;
        console.log(a[0],Object.keys(a).join(),Reflect.ownKeys(a).join());
        console.log(JSON.stringify(Object.getOwnPropertyDescriptor(a,'0')));
        console.log(delete a[0],a[0]);
        Object.defineProperty(a,3,{value:7});
        a.length=1;
        console.log(a.length,delete a[3],Object.keys(a).join(),Reflect.ownKeys(a).join());
        try{(function(){'use strict';a[3]=4;})()}catch(e){console.log(e.name);}
    """, '9 1 0,1,length\n{"value":9,"writable":false,"enumerable":false,"configurable":true}\n'
         'true undefined\n4 false 1 1,3,length\nTypeError'),
    "array-accessor": ("""
        let x=1;const a=[];
        Object.defineProperty(a,'2',{get(){return x+this.length;},set(v){x=v;},configurable:true});
        console.log(a.length,a[2],Object.keys(a).length,Reflect.ownKeys(a).join());
        a[2]=5;
        console.log(a[2],a.at(-1),JSON.stringify(a),[...a].join());
        Object.defineProperty(a,'foo',{get(){return this.length;},enumerable:true});
        console.log(a.foo,Object.keys(a).join(),a.map(x=>x+1).join(),a.reduce((x,y)=>x+y,0));
    """, "3 4 0 2,length\n8 8 [null,null,8] ,,8\n3 foo ,,9 8"),
    "array-length-descriptor": ("""
        const a=[1,2,3];
        Object.defineProperty(a,'length',{value:2,writable:false});
        a[3]=4;a.length=8;
        console.log(a.length,a[3],Reflect.defineProperty(a,'2',{value:9}));
        console.log(JSON.stringify(Object.getOwnPropertyDescriptor(a,'length')));
        try{a.push(9);}catch(e){console.log(e.name);}
        const b=[1,2,3,4];
        Object.defineProperty(b,1,{configurable:false});
        Object.defineProperty(b,3,{get(){return 42;}});
        b.length=1;
        console.log(b.length,b[3],b[1]);
        b[3]=77;
        console.log(b[3]);
    """, '2 undefined false\n{"value":2,"writable":false,"enumerable":false,"configurable":false}\n'
         'TypeError\n2 undefined 2\n77'),
    "array-descriptor-jit": ("""
        function read(a){return a[0]+1;}
        function write(a,b){a[0]=b;return a[0];}
        const a=[2];let x=0;
        for(let i=0;i<9000;i++){x=write(a,i);x=read(a);}
        Object.defineProperty(a,0,{value:42,writable:false});
        for(let i=0;i<9000;i++){x=write(a,i);x=read(a);}
        console.log(x,a[0]);
        Object.defineProperty(a,0,{get(){return 51;}});
        for(let i=0;i<9000;i++){x=read(a);}
        console.log(x);
    """, "43 42\n52"),
    "yield-name": ("const yield=1;function f(yield){return yield+1;}console.log(yield,f(3));", "1 4"),
    "yield-strict": ("'use strict';let yield=1;", None),
    "yield-formal": ("function* g(yield){}", None),
    "symbol-text": (r"""
        console.log(String(Symbol("😀".repeat(30))).length,String(Symbol("a\0b")).length);
    """, "68 11"),
    "error-attributes": ("""
        const e=Error('bad',{cause:2});e.extra=9;
        console.log(JSON.stringify(e),JSON.stringify({...e}),Object.keys(e).join());
        for(const name of ['message','cause']){
            const d=Object.getOwnPropertyDescriptor(e,name);
            console.log(d.value,d.enumerable,d.configurable,d.writable);
        }
        e.cause=8;console.log(Object.keys(e).length,e.cause);
        Object.defineProperty(e,'cause',{enumerable:true});
        console.log(Object.keys(e).length,e.cause,Object.getOwnPropertyDescriptor(e,'cause').configurable);
        delete e.message;e.message='again';
        console.log(Object.keys(e).length,String(e),Object.getOwnPropertyDescriptor(e,'message').enumerable);
    """, '{"extra":9} {"extra":9} extra\nbad false true true\n2 false true true\n'
         '1 8\n2 8 true\n3 Error: again true'),
    "error-accessor": ("""
        const e=Error('bad',{cause:42});
        Object.defineProperty(e,'message',{get(){return this.cause;},enumerable:true});
        console.log(e.message,Object.keys(e).join(),String(e));
        for(let i=0;i<18;i++)e['k'+i]=i;
        console.log(Object.keys(e).length);
        Object.freeze(e);
        console.log(Object.getOwnPropertyDescriptor(e,'cause').writable,delete e.cause);
    """, "42 message Error: 42\n19\nfalse false"),
    "intrinsic-error-prototype": ("""
        for(const f of [()=>null.x,()=>{let x=x;},()=>Array.from(null)]){
            try{f();}catch(e){console.log(e.name,e.constructor.name,Object.keys(e).length,e instanceof Error);}
        }
        class E extends Error {constructor(c){super('bad',{cause:c});this.code=2;}}
        const e=new E(3);
        console.log(e instanceof E,e instanceof Error,e.name,e.cause,e.code,Object.keys(e).join(),String(e));
        console.log(Error.prototype.toString.call({name:12,message:false}));
        try{Error.prototype.toString.call(1);}catch(e){console.log(e.name);}
    """, "TypeError TypeError 0 true\nReferenceError ReferenceError 0 true\nTypeError TypeError 0 true\n"
         "true true Error 3 2 code Error: bad\n12: false\nTypeError"),
    "string-conversion": ("""
        const log=[];
        const x={get [Symbol.toPrimitive](){log.push('get');return h=>{log.push(h);return 'hi';};},
                 toString(){return 'no';}};
        console.log(Error(x).message,Symbol(x).description,String(x),log.join());
        const y={toString(){return {};},valueOf(){return 'ok';}};
        console.log(new Error(y).message,Error([1,[2,3]]).message);
        try{Error({toString(){return {};}});}catch(e){console.log(e.name);}
        try{Error({[Symbol.toPrimitive](){throw 9;}});}catch(e){console.log(e);}
    """, "hi hi hi get,string,get,string,get,string\nok 1,2,3\nTypeError\n9"),
    "symbol-property-key": ("""
        const sym=Symbol();let n=0;
        const o={},k={[Symbol.toPrimitive](hint){if(hint!=='string')throw 8;n++;return sym;}};
        Object.defineProperty(o,k,{value:4,configurable:true,writable:true});
        console.log(o[sym],o[k],Object.hasOwn(o,k),Object.getOwnPropertyDescriptor(o,k).value,n);
        o[k]=8;console.log(o[sym],k in o,delete o[k],Object.hasOwn(o,sym),n);
        const bad={[Symbol.toPrimitive](){throw 7;}};
        try{o[bad]=1;}catch(e){console.log(e,Reflect.ownKeys(o).length);}
    """, "4 4 true 4 4\n8 true true false 7\n7 0"),
    "array-length-conversion": ("""
        const a=[2];let n=0;
        const v={valueOf(){n++;return 2;}};
        a.length=v;console.log(n,a.length);
        Object.defineProperty(a,'length',{value:v});console.log(n,a.length);
        try{a.length={valueOf(){return ++n;}};}catch(e){console.log(e.name,n,a.length);}
    """, "2 2\n4 2\nRangeError 6 2"),
    "array-frozen-accessor": ("""
        const a=[1,,3];let x=0;
        Object.defineProperty(a,0,{get(){return x;},set(y){x=y;}});
        Object.freeze(a);a[0]=7;a[1]=4;a[2]=77;
        console.log(Object.isFrozen(a),Object.isExtensible(a),a.join(),delete a[2],delete a[1]);
        console.log(JSON.stringify(Object.getOwnPropertyDescriptor(a,2)));
        try{a.fill(1);}catch(e){console.log(e.name);}
        try{(function(){'use strict';a[2]=1;})();}catch(e){console.log(e.name);}
    """, 'true false 7,,3 false true\n{"value":3,"writable":false,"enumerable":true,"configurable":false}\n'
         'TypeError\nTypeError'),
    "array-frozen-jit": ("""
        function f(a,v){a[0]=v;return a[0];}
        const a=[1,2];let v=0;
        for(let i=0;i<9000;i++)v=f(a,i);
        Object.freeze(a);
        for(let i=0;i<9000;i++)v=f(a,i+3);
        a.length=0;
        console.log(v,a[0],a.length,Object.isFrozen(a),Reflect.defineProperty(a,'0',{value:77}));
    """, "8999 8999 2 true false"),
    "array-prevent-extensions": ("""
        const a=[1,,3];Object.preventExtensions(a);
        console.log(Object.isFrozen(a),Object.isExtensible(a));
        a[0]=8;a[1]=11;console.log(a.join(),Reflect.defineProperty(a,1,{value:33}));
        try{a.push(11);}catch(e){console.log(e.name);}
        a.length=1;console.log(a.length,Object.isFrozen(Object.preventExtensions({})));
    """, "false false\n8,,3 false\nTypeError\n1 true"),
    "iterator-array": ("""
        const a=[3,5];
        console.log(a[Symbol.iterator]===a.values,[...a.keys()].join(),JSON.stringify([...a.entries()]));
        const it=a.values();a[0]=9;
        console.log(it[Symbol.iterator]()===it,it.next().value);
        a.push(6);console.log([...it].join(),it.next().done);
        a.push(7);console.log(it.next().done);
        a[Symbol.iterator]=a.keys;console.log([...a].join());
        a[Symbol.iterator]=null;console.log(Array.from(a).join());
        try{console.log([...a]);}catch(e){console.log(e.name);}
    """, "true 0,1 [[0,3],[1,5]]\ntrue 9\n5,6 true\ntrue\n0,1,2,3\n9,5,6,7\nTypeError"),
    "iterator-reentry": ("""
        const a=[0,1,2,3];const it=a.values();
        Object.defineProperty(a,0,{get(){return 10+it.next().value;}});
        console.log(it.next().value,it.next().value,it.next().value,it.next().done);
        const str='😀👏'[Symbol.iterator]();
        console.log(str.next().value,str.next().value,str.next().done,Reflect.ownKeys(str).length);
        const bytes=new Uint8Array(3);bytes[0]=5;bytes[1]=7;
        console.log(bytes[Symbol.iterator]===bytes.values,[...bytes].join(),[...bytes.keys()].join(),
                    JSON.stringify([...bytes.entries()]));
    """, "11 2 3 true\n😀 👏 true 0\ntrue 5,7,0 0,1,2 [[0,5],[1,7],[2,0]]"),
    "iterator-rehash": ("""
        const m=new Map();
        for(let i=0;i<7;i++)m.set(i,i*2);
        const it=m.keys();console.log(it.next().value,it.next().value);
        m.delete(0);m.delete(2);m.delete(4);
        for(let i=7;i<30;i++)m.set(i,i*2);
        console.log([...it].join(),m[Symbol.iterator]===m.entries);
        const s=new Set([3,5]);const t=s[Symbol.iterator]();
        console.log(t.next().value,s[Symbol.iterator]===s.values,s.keys===s.values);
        s.delete(5);s.add(7);
        console.log(t.next().value,t.next().done,JSON.stringify([...s.entries()]));
    """, "0 1\n3,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29 true\n"
         "3 true true\n7 true [[3,3],[7,7]]"),
    "iterator-clear": ("""
        const m=new Map([[1,2],[3,4]]);
        const it=m.entries();console.log(it.next().value.join());
        m.clear();m.set(5,6);console.log(JSON.stringify([...it]));
        for(const [k,v] of m){console.log(k,v);if(k===5){m.clear();m.set(7,8);}}
        m.forEach((v,k)=>{console.log(k,v);if(k===7){m.clear();m.set(8,9);}});
    """, "1,2\n[[5,6]]\n5 6\n7 8\n7 8\n8 9"),
    "async-iterator-value": ("""
        const a={i:0,[Symbol.asyncIterator](){return this;},
                 async next(){return {value:Promise.resolve(this.i++),done:this.i>2};}};
        async function run(){for await(const x of a)console.log(typeof x.then,await x);}
        run();void 0;
    """, "function 0\nfunction 1"),
    "pattern-overrides": ("""
        const o={[Symbol.replace](s,v){return s+':'+v;},[Symbol.search](s){return s.length;},
                 [Symbol.split](s,n){return [n,s];}};
        console.log('xxx'.replace(o,'y'),'xx'.replaceAll(o,7),'xxx'.search(o),'xxx'.split(o,2).join());
        const a={[Symbol.match](s){return s+1;}}, b={[Symbol.matchAll](s){return s+7;}};
        console.log('abc'.match(a),'abc'.matchAll(b));
        const log=[];
        const p={get [Symbol.match](){log.push('match');return true;},
                 get flags(){log.push('flags');return 'g';},
                 get [Symbol.replace](){log.push('replace');return function(s,v){log.push(arguments.length);return v+s;};}};
        console.log('foo'.replaceAll(p,'!'),log.join());
    """, "xxx:y xx:7 3 2,xxx\nabc1 abc7\n!foo match,flags,replace,2"),
    "pattern-guards": ("""
        const o={[Symbol.match]:false,toString(){return 'a';}};
        console.log('abc'.includes(o),'abc'.startsWith(o),'aba'.endsWith(o));
        for(const f of [()=>''.includes(/x/),()=>''.endsWith(/x/),()=>''.startsWith(/x/),
                        ()=>''.match({[Symbol.match]:12})]){
            try{f();}catch(e){console.log(e.name);}
        }
    """, "true true true\nTypeError\nTypeError\nTypeError\nTypeError"),
    "uncaught-mixed": ("1n+1;", ("uncaught", "TypeError")),
    "function-declaration-binding": ("""
        function outer() {
            function declared(){return declared;}
            let saved=declared;
            declared=7;
            console.log(saved(),declared);
        }
        outer();
    """, "7 7"),
    "function-expression-binding": ("""
        const f=function inner() {
            console.log(inner=1,inner===f);
            return ()=>inner=3;
        };
        const strict=function name() {
            'use strict';
            try { name=9; } catch(e) { console.log(e.name,name===strict); }
        };
        console.log(f()());
        strict();
    """, "1 true\n3\nTypeError true"),
    "invalid-strict-name": ("function eval(){'use strict';}", None),
    "invalid-strict-binding": ("'use strict';var public;", None),
    "invalid-duplicate-label": ("label: {label: break label;}", None),
    "strict-async-name": ("'use strict';async function await(){} console.log(typeof await);", "function"),
    "delete-unary-expression": ("""
        let calls=0;
        const o={x:3};
        console.log(delete void (calls++,o.x),delete !o.x,calls,o.x);
    """, "true true 1 3"),
    "invalid-new-target-value": ("""
        for (const v of [null,undefined,1,'a',false]) {
            try { new v(); } catch(e) { console.log(e.name); }
        }
    """, "TypeError\nTypeError\nTypeError\nTypeError\nTypeError"),
    "uncaught-const": ("const x=1;x=2;", ("uncaught", "TypeError")),
    "uncaught-tdz": ("{typeof x;let x;}", ("uncaught", "ReferenceError")),
    "uncaught-strict": ("'use strict';absent=1;", ("uncaught", "ReferenceError")),
    "strict-with": ('"use strict";with({}){}', None),
    "strict-delete": ('"use strict"; let x=1; delete x;', None),
    "duplicate": ('let a=1;let a=2;', None),
}


# Guard both directions of the format transition. The callback in
# json-callbacks adds a small integer, which introduced OP_JS_ADDI in XJB4.
FORMATS = {
    "json-escape": b"XJB3",
    "json-callbacks": b"XJB4",
    "uncaught-const": b"XJB5",
    "uncaught-tdz": b"XJB5",
    "strict-global": b"XJB5",
    "bigint": b"XJB5",
    "sparse-array": b"XJB5",
    "constructor-context": b"XJB6",
    "class-static": b"XJB6",
    "spread-window": b"XJB6",
    "generator-start": b"XJB7",
    "generator-delegate": b"XJB7",
    "async-generator-order": b"XJB7",
    "iterator-break": b"XJB7",
    "iterable-pattern": b"XJB8",
    "object-rest-key": b"XJB8",
    "resource-unwind": b"XJB8",
    "with-scope": b"XJB9",
    "with-closure": b"XJBB",
    "delete-name": b"XJBB",
    "wide-constant-index": b"XJBA",
    "template-site": b"XJBA",
    "template-method": b"XJBA",
}


def run(cmd, mode):
    try:
        p = subprocess.run(cmd, capture_output=True, timeout=10)
    except subprocess.TimeoutExpired:
        return "<timeout>"
    out = p.stdout.decode(errors="backslashreplace").rstrip("\n")
    err = p.stderr.decode(errors="backslashreplace")
    if p.returncode == 0:
        return out
    if mode in ("node", "quickjs") and p.returncode == 1:
        for name in ("TypeError", "ReferenceError"):
            if name + ":" in err:
                return ("uncaught", name)
    if p.returncode == 2 and err.startswith("Uncaught "):
        return ("uncaught", err.split()[1].rstrip(":"))
    if p.returncode == 1 and (out.startswith("Compile error:") or "SyntaxError" in err):
        return None
    return f"exit {p.returncode} {out} {err}"


def main(cases=CASES, formats=FORMATS, description=__doc__):
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument("--build", type=Path, default=Path("build"))
    parser.add_argument("--reference", action="store_true", help="also verify against Node and QuickJS")
    parser.add_argument("cases", nargs="*")
    opt = parser.parse_args()
    d = opt.build
    failed = total = 0
    with tempfile.TemporaryDirectory(dir=d) as td:
        for name in opt.cases or cases:
            source, expected = cases[name]
            js = Path(td) / (name + ".js")
            bc = js.with_suffix(".xjb")
            js.write_text(source, encoding="utf-8")
            commands = {
                "cli": [d/"xjs", "run", js],
                "interp": [d/"xjs", "--no-jit", "run", js],
                "host": [d/"c_host_test", "--eval-file", js],
                "compile": [d/"xjs", "compile", js, bc],
            }
            if expected is not None:
                commands["host-xjb"] = [d/"c_host_test", "--eval-xjb", bc]
            if opt.reference:
                commands.update(node=["node", js], quickjs=["bench/quickjs/qjs", js])
            for mode, cmd in commands.items():
                actual = run(cmd, mode)
                if mode == "compile" and expected is not None:
                    if isinstance(actual, str) and actual.startswith("Compiled ") and bc.is_file():
                        with bc.open("rb") as module:
                            magic = module.read(4)
                        if name in formats and magic != formats[name]:
                            actual = f"expected {formats[name]!r} header, got {magic!r}"
                        else:
                            mode = "rt"
                            actual = run([d/"xjs-rt", bc], mode)
                    else:
                        actual = f"compilation failed {actual!r}"
                # CreateJSONParseRecord uses the last definition for duplicate
                # keys. QuickJS 2026-06-04 loses its source. Keep this visible
                # and require the specified result on every XJS path and Node.
                if name == "json-duplicate-source" and mode == "quickjs" and actual == "1 undefined":
                    print(f"{name} {mode}: known reference difference {actual!r}")
                    continue
                total += 1
                if actual != expected:
                    failed += 1
                    print(f"{name} {mode}: expected {expected!r}, got {actual!r}")
    print(f"Passed {total-failed}/{total} checks")
    return bool(failed)


if __name__ == "__main__":
    raise SystemExit(main())
