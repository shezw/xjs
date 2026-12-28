/*
 * XJS Engine — ES2022+ Stdlib & Aster Builtin Execution Verification Harness
 * projects/xjs/tests/stdlib_test.c
 */
#include "xjs.h"
#include "xjs_stdlib.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void run_check(XjsVm *vm, const char *name, const char *code, const char *expected) {
    XjsVal out = xjs_undefined();
    XjsStatus st = xjs_eval(vm, code, strlen(code), &out);
    if (st != XJS_OK) {
        XjsVal ex = xjs_get_exception(vm);
        XjsVal en = xjs_obj_get(vm, ex, "name"), emv = xjs_obj_get(vm, ex, "message");
        XjsVal es = xjs_is_string(emv) ? emv : xjs_to_string(vm, ex);
        size_t nl = 0, el = 0;
        const char *nm = xjs_is_string(en) ? xjs_as_cstr(vm, en, &nl) : "";
        const char *em = xjs_as_cstr(vm, es, &el);
        fprintf(stderr, "[FAIL] %s: status=%d err=%s exc=%.*s: %.*s\n",
                name, (int)st, xjs_last_error_msg(vm), (int)nl, nm ? nm : "", (int)el, em ? em : "");
        xjs_clear_exception(vm);
        exit(1);
    }
    xjs_drain_microtasks(vm);
    XjsVal s = xjs_to_string(vm, out);
    size_t l = 0; const char *got = xjs_as_cstr(vm, s, &l);
    if (!got || strcmp(got, expected) != 0) {
        fprintf(stderr, "[FAIL] %s: expected '%s', got '%.*s'\n", name, expected, (int)l, got ? got : "<null>");
        exit(1);
    }
    printf("[PASS] %s => %s\n", name, expected);
}

static XjsVal eval_aster_builtin_file(XjsVm *vm, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "[SKIP] cannot open %s\n", path); return xjs_undefined(); }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = (char *)malloc((size_t)sz + 1);
    size_t rd = fread(buf, 1, (size_t)sz, f);
    buf[rd] = '\0';
    fclose(f);

    XjsVal fn = xjs_undefined();
    XjsStatus st = xjs_eval(vm, buf, rd, &fn);
    free(buf);
    if (st != XJS_OK) {
        XjsVal ex = xjs_get_exception(vm);
        XjsVal es = xjs_to_string(vm, ex);
        size_t el = 0; const char *em = xjs_as_cstr(vm, es, &el);
        fprintf(stderr, "[FAIL] Aster builtin %s eval: status=%d err=%s exc=%.*s\n",
                path, (int)st, xjs_last_error_msg(vm), (int)el, em ? em : "");
        xjs_clear_exception(vm);
        exit(1);
    }
    printf("[PASS] Aster builtin eval: %s\n", path);
    return fn;
}

static XjsVal collect_now(XjsVm *vm, void *data, XjsVal receiver, int argc, const XjsVal *argv) {
    (void)data; (void)receiver; (void)argc; (void)argv;
    xjs_gc_collect(vm);
    return xjs_undefined();
}

int main(void) {
    XjsConfig cfg = {0};
    cfg.quiet_print = true;
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm != NULL);
    xjs_install_stdlib(vm);

    run_check(vm, "Function and constructor descriptors",
        "(() => {"
        "const f = (a, b = 1, ...tail) => tail.length;"
        "const d = Object.getOwnPropertyDescriptor(f, 'length');"
        "let s = [f.name, f.length, f(0,1,2,3), d.configurable, d.enumerable, d.writable,"
        "Object.hasOwn(f,'prototype'), Array.prototype.constructor===Array,"
        "String.fromCodePoint.name, Math.max.length, Reflect.apply.length, Date.length];"
        "f.length = 9; s.push(f.length, delete f.length, Object.hasOwn(f,'length'), f.length);"
        "Object.defineProperty(f,'name',{value:'renamed'}); s.push(f.name);"
        "return s.join('|'); })()",
        "f|1|2|true|false|false|false|true|fromCodePoint|2|3|7|1|true|false|0|renamed");

    run_check(vm, "Distinct dynamic function prototypes",
        "(() => {"
        "const gp=Object.getPrototypeOf(function*(){}), ap=Object.getPrototypeOf(async()=>0);"
        "let seen=0, arg={toString(){seen++;return 'yield 7';}};"
        "const g=new gp.constructor(arg);"
        "return [gp!==ap,gp.constructor.name,ap.constructor.name,Object.hasOwn(gp,'length'),"
        "g.name,g().next().value,seen].join('|');})()",
        "true|GeneratorFunction|AsyncFunction|false|anonymous|7|1");

    run_check(vm, "Function source without name lookup",
        "(() => {let n=0;function f(){}"
        "Object.defineProperty(f,'name',{get(){n++;throw 1;}});"
        "let text=Function.prototype.toString.call(f);"
        "try{Function.prototype.toString.call({});}catch(e){if(e instanceof TypeError)n+=2;}"
        "return [text.includes('[native code]'),String(Math.abs),n].join('|');})()",
        "true|function abs() { [native code] }|2");

    run_check(vm, "Arguments and boxed arithmetic",
        "(function(){let n=0;"
        "try{Object(1n)+1;}catch(e){if(e instanceof TypeError)n++;}"
        "try{Object(1n)>>1;}catch(e){if(e instanceof TypeError)n++;}"
        "return [Array.isArray(arguments),arguments.constructor===Object,"
        "Object.getPrototypeOf(arguments)===Object.prototype,n,Object(42)==42].join('|');})(1)",
        "false|true|true|2|true");

    run_check(vm, "Boxed primitives and JSON",
        "(() => {const s=Symbol('ok');let failed=false;"
        "try{JSON.stringify(Object(3n));}catch(e){failed=e instanceof TypeError;}"
        "return [failed,Object(s).valueOf()===s,Object(s).description,"
        "Object(65535n).toString(16),JSON.stringify([Object(3),Object(false),Object('x')]),"
        "Object.hasOwn(Proxy,'prototype')].join('|');})()",
        "true|true|ok|ffff|[3,false,\"x\"]|false");

    /* ECMA-262 IteratorDestructuringAssignmentEvaluation calls IteratorStep
       for an elision without reading value. The vendored QuickJS reads it. */
    run_check(vm, "Elision skips IteratorValue but closes unfinished iterators",
        "(() => {let log='';const iter={"
        "[Symbol.iterator](){return this;},next(){log+='n';return {get value(){log+='v';return 7;}};},"
        "return(){log+='r';return {};}};"
        "let [,a]=iter;let []=iter;"
        "iter.next=()=>({get value(){throw 'unreachable';}});let [,]=iter;"
        "return [a,log].join('|');})()",
        "7|nnvrrr");

    run_check(vm, "Resource scope and suppressed errors",
        "(() => {let log='';function obj(x){return {[Symbol.dispose](){log+=x;}};}"
        "function f(){using a=obj('a'),b=obj('b');return 7;}"
        "let v=f();for(using c=obj('c');;){break;}"
        "for(using d of [obj('d'),obj('e')]){if(log==='bac')continue;break;}"
        "try{using r={[Symbol.dispose](){throw 'dispose';}};throw 'body';}"
        "catch(e){return [v,log,e instanceof SuppressedError,e.error,e.suppressed].join('|');}})()",
        "7|bacde|true|dispose|body");

    run_check(vm, "Await resource body",
        "var resourceLog=[];(async()=>{await using a={[Symbol.dispose](){resourceLog.push('a');}};"
        "await using b={[Symbol.asyncDispose](){return Promise.resolve().then(()=>resourceLog.push('b'));}};"
        "resourceLog.push('body');})().then(()=>resourceLog.push('end'));resourceLog.join(',')",
        "body");
    run_check(vm, "Await resource fallback and asynchronous cleanup",
        "resourceLog.join(',')", "body,b,a,end");

    run_check(vm, "Eval completion through a resource declaration and finally",
        "[eval('4; {using x=null;}'),eval('try{3;}finally{2;}'),eval('5; if(false) 1;')].join('|')",
        "4|3|");

    run_check(vm, "Iterable construction and receiver order",
        "(() => {"
        "let log=''; function C(){log+='C';}"
        "const data={get [Symbol.iterator](){log+='G';return function(){log+='I';return [6,7].values();};}};"
        "const a=Array.from.call(C,data,x=>x+1);"
        "let ta=new Int32Array({0:3,1:5,length:2}), dst={};"
        "let ok=Reflect.set(ta,0,7,dst)&&Reflect.set(ta,3,{valueOf(){throw 1;}},'x');"
        "return [a instanceof C,a[0],a[1],a.length,log,new BigInt64Array([3n,5n]).toLocaleString(),"
        "ta.join('/'),dst[0],ok,Reflect.get({get x(){return this[0];}},'x',dst)].join('|');})()",
        "true|7|8|2|GCI|3,5|3/5|7|true|7");

    run_check(vm, "Converted operands and boxed receivers",
        "(() => {class N extends Number{} const n=new N(7);"
        "let x=n, obj={v:'3'}, old=x++;const tag=Object.prototype.toString;"
        "return [x,old===7,obj.v++===3,obj.v,n instanceof N,n instanceof Number,"
        "tag.call(n),tag.call(Object(false)),n.toFixed(2),String.fromCharCode(Object(65)),"
        "parseInt('11',Object(2)),parseInt('08'),Object.is(parseFloat('-0'),-0),"
        "Function('return typeof anonymous')()].join('|');})()",
        "8|true|true|4|true|true|[object Number]|[object Boolean]|7.00|A|3|8|true|undefined");

    run_check(vm, "String conversions preserve code units and abrupt completion",
        "(() => {const bad='x\\uD800y\\uDC00';let n=0;"
        "try{'a'.concat({toString(){throw 1;}},{toString(){n++;}});}catch(e){}"
        "return [n,'\\uFEFF\\u3000x\\u00A0'.trim(),'a'.concat(Object('b')),"
        "bad.isWellFormed(),bad.toWellFormed()==='x\\uFFFDy\\uFFFD',"
        "'\\uD83D'.concat('\\uDE00').isWellFormed(),"
        "JSON.stringify({a:1},null,new Number(1.5))==='{\\n \"a\": 1\\n}'].join('|');})()",
        "0|x|ab|false|true|true|true");

    run_check(vm, "Empty strings and String objects",
        "var boxedEmpty=new String('');"
        "[!!'',Boolean(''),!!boxedEmpty,boxedEmpty instanceof String,"
        "boxedEmpty.valueOf()==='',new String('ab').length].join('|');",
        "false|false|true|true|true|2");

    run_check(vm, "Dynamic source errors",
        "var errors=[];"
        "try {eval('var = ;');} catch(e){errors.push(e instanceof SyntaxError);}"
        "try {new Function('var = ;');} catch(e){errors.push(e instanceof SyntaxError);}"
        "errors.join('|');", "true|true");

    run_check(vm, "Shared backing, endian access and bounds",
        "var bytes=new Uint8Array([0,0,0,0]), dv=new DataView(bytes.buffer);"
        "dv.setUint16(0,258);dv.setUint16(2,258,true);"
        "var bufferChecks=[bytes.buffer===dv.buffer,bytes.buffer instanceof ArrayBuffer,"
        "bytes[0],bytes[1],bytes[2],bytes[3]];"
        "for(var off of [-1,3,4294967296]){"
        "try {dv.getUint16(off);} catch(e){bufferChecks.push(e.name);}}"
        "bufferChecks.join('|');", "true|true|1|2|2|1|RangeError|RangeError|RangeError");

    run_check(vm, "Sparse borrowed array methods",
        "var visited=[], source={0:7,2:9,length:3};"
        "var mapped=Array.prototype.map.call(source,function(v,i){visited.push(i);return v+1;});"
        "[visited.join(','),mapped.length,1 in mapped,mapped[2]].join('|');",
        "0,2|3|false|10");

    run_check(vm, "Object.defineProperty+descriptors",
        "var o = Object.create(null);"
        "Object.defineProperty(o, 'x', { get: function(){ return 41; }, enumerable: true, configurable: true });"
        "var d = Object.getOwnPropertyDescriptor(o, 'x');"
        "[o.x, typeof d.get, d.enumerable, Object.keys(o).join(',')].join('|');",
        "41|function|true|x");

    run_check(vm, "Prototype setter after cached own-property transition",
        "function assignX(o, value) { o.x = value; }"
        "for (let i = 0; i < 100; i++) assignX({}, i);"
        "var assigned = 0, proto = {};"
        "Object.defineProperty(proto, 'x', {set: function(v) { assigned += v; }});"
        "assignX(Object.create(proto), 17); assigned;", "17");

    run_check(vm, "Getter after cached chained reads",
        "function readChain(o) { return o.next.child.data.x; }"
        "var gets = 0, row = {next: {child: {data: {x: 3}}}};"
        "for (let i = 0; i < 100; i++) readChain(row);"
        "Object.defineProperty(row.next.child, 'data', {"
        "  get: function() { gets++; return {x: 7}; }"
        "});"
        "[readChain(row), gets].join('|');", "7|1");

    run_check(vm, "Function.call+apply+bind",
        "function add(a, b) { return this.base + a + b; }"
        "var bound = add.bind({ base: 10 }, 5);"
        "[add.call({base:1},2,3), add.apply({base:2},[3,4]), bound(7)].join(',');",
        "6,9,22");

    assert(xjs_set_global(vm, "collectNow", xjs_new_native_function(vm, collect_now, NULL)));
    run_check(vm, "Revocation during a proxy lookup",
        "(() => {"
        "let revoke;const pair=Proxy.revocable(new Proxy(Object.freeze({x:9}),{"
        "getOwnPropertyDescriptor(t,k){collectNow();return Reflect.getOwnPropertyDescriptor(t,k);}}),"
        "{get(){revoke();return 8;}});revoke=pair.revoke;"
        "let n=0;try{pair.proxy.x;}catch(e){if(e instanceof TypeError)n++;}"
        "revoke();try{Object.keys(pair.proxy);}catch(e){if(e instanceof TypeError)n++;}"
        "const callable=Proxy.revocable(function(){},{});callable.revoke();"
        "try{callable.proxy();}catch(e){if(e instanceof TypeError)n++;}"
        "return [n,typeof callable.proxy].join('|');})()", "3|function");

    run_check(vm, "Proxy keys, receiver and invariants",
        "(() => {"
        "const t={a:1,b:2}, sym=Symbol('k');t[sym]=4;"
        "const p=new Proxy(t,{ownKeys(){return [sym,'b','a'];}});"
        "const keys=Reflect.ownKeys(p);let n=0;"
        "try{Object.keys(new Proxy(t,{ownKeys(){return ['a','a'];}}));}catch(e){if(e instanceof TypeError)n++;}"
        "Object.preventExtensions(t);"
        "try{Reflect.ownKeys(new Proxy(t,{ownKeys(){return ['a','b'];}}));}catch(e){if(e instanceof TypeError)n++;}"
        "let a=[,],r;Object.setPrototypeOf(a,new Proxy({},{set(t,k,v,o){r=o;return true;}}));a[0]=1;"
        "return [keys[0]===sym,Object.keys(p).join(),n,r===a,Object.hasOwn(a,0)].join('|');})()",
        "true|b,a|2|true|false");

    run_check(vm, "Construct through wrapper chains",
        "(() => {"
        "class Sub extends Array {get marker(){return 7;}}"
        "const Wrapped=new Proxy(new Proxy(Array.bind(null,1),{}),{});"
        "const a=Reflect.construct(Wrapped,[2],Sub);"
        "const f=(function add(a,b,c){}).bind(null,1);"
        "return [Array.isArray(a),a instanceof Sub,a.marker,a.join(),f.length,f.name].join('|');})()",
        "true|true|7|1,2|2|bound add");

    run_check(vm, "Lexical with and strict direct eval",
        "(() => {let probes=0;const p=new Proxy({x:2},{has(t,k){probes++;return k in t;}});"
        "function read(){with(p){return x;}}"
        "function direct(){'use strict';try{eval('with({}){}');}catch(e){return e instanceof SyntaxError;}}"
        "return [read(),probes,direct(),typeof (0,eval)('with({}){}')].join('|');})()",
        "2|2|true|undefined");

    run_check(vm, "Symbol+Proxy+Reflect",
        "var s = Symbol('tag');"
        "var target = { a: 1, [s]: 99 };"
        "var p = new Proxy(target, { get(t, k) { return k === 'a' ? t.a * 10 : Reflect.get(t, k); } });"
        "[p.a, p[s], Reflect.has(target, 'a'), Object.prototype.toString.call({[Symbol.toStringTag]:'Foo'})].join('|');",
        "10|99|true|[object Foo]");

    run_check(vm, "RegExp+String.split+replace+match",
        "var re = /([a-z]+)(\\d+)/gi;"
        "var m = 'a1 b22 c333'.match(re);"
        "var sp = 'one,  two;three'.split(/[,;]\\s*/);"
        "var rp = 'foo1 bar2'.replace(/([a-z]+)(\\d+)/g, function(all, w, n){ return w.toUpperCase() + ':' + n; });"
        "[m.join(','), sp.join('|'), rp, /abc/i.test('xABCy'), /abc/gi.ignoreCase].join(' / ');",
        "a1,b22,c333 / one|two|three / FOO:1 BAR:2 / true / true");

    run_check(vm, "ArrayBuffer+TypedArray+DataView",
        "var ab = new ArrayBuffer(16);"
        "var dv = new DataView(ab);"
        "dv.setUint32(0, 0x11223344, false);"
        "dv.setFloat32(4, 3.5, true);"
        "var u8 = new Uint8Array(ab, 0, 4);"
        "var sub = u8.subarray(1, 3);"
        "[ArrayBuffer.isView(u8), u8.join(','), sub.join(','), dv.getFloat32(4, true), u8.slice(0,2).join(',')].join('|');",
        "true|17,34,51,68|34,51|3.5|17,34");

    run_check(vm, "Map+Set+WeakMap+WeakRef",
        "var mp = new Map([['k1', 10], ['k2', 20]]);"
        "var st = new Set([1, 2, 2, 3]);"
        "var obj = { id: 7 };"
        "var wm = new WeakMap(); wm.set(obj, 'secret');"
        "var wr = new WeakRef(obj);"
        "[mp.size, mp.get('k2'), st.size, st.has(2), wm.get(obj), wr.deref().id].join('|');",
        "2|20|3|true|secret|7");

    run_check(vm, "Promise.all+allSettled+withResolvers+JSON",
        "var res_str = '';"
        "var wr = Promise.withResolvers();"
        "Promise.all([Promise.resolve(1), wr.promise]).then(function(v){ res_str = JSON.stringify(v); });"
        "wr.resolve(2);"
        "var j = JSON.parse('{\"x\":42}'); j.x;",
        "42");
    run_check(vm, "Promise.all result after drain", "res_str;", "[1,2]");

    run_check(vm, "Promise result elements bypass inherited setters",
        "var setterCount=0, settledValue;"
        "Object.defineProperty(Array.prototype,'0',{configurable:true,set(v){setterCount++;}});"
        "Promise.allSettled([17]).then(a=>{settledValue=a[0].value;});"
        "setterCount;", "0");
    run_check(vm, "Promise own elements after drain",
        "delete Array.prototype[0];[setterCount,settledValue].join('|');", "0|17");

    run_check(vm, "Promise subclass, resolver and thenable hooks",
        "var promiseTrace=[];"
        "class Deferred extends Promise {static get [Symbol.species](){return Promise;}}"
        "var pair=Deferred.withResolvers(), observed=pair.promise;"
        "var nextValue=observed.then(v=>promiseTrace.push(v));"
        "var source=Promise.resolve(0);"
        "Object.defineProperty(source,'then',{get(){promiseTrace.push('get');"
        "return function(ok,no){promiseTrace.push('then');ok(17);no(18);};}});"
        "pair.resolve(source);pair.reject(19);"
        "[observed instanceof Deferred,nextValue.constructor===Promise,pair.resolve.length,"
        "pair.resolve.name==='',promiseTrace.join(',')].join('|');", "true|true|1|true|get");
    run_check(vm, "Promise job order", "promiseTrace.join(',');", "get,then,17");

    run_check(vm, "Promise combinator closes an iterator on first failed resolve",
        "var closedPromise=0,promiseReason=0;"
        "class Broken extends Promise {static resolve(){throw 23;}}"
        "function* tasks(){try{yield 1;closedPromise+=100;yield 2;}finally{closedPromise++;}}"
        "Broken.all(tasks()).catch(e=>{promiseReason=e;});closedPromise;", "1");
    run_check(vm, "Promise abrupt completion", "promiseReason;", "23");

    run_check(vm, "Promise keyed results and try identity",
        "var dictResult, sentinel=Promise.resolve(7);"
        "Promise.allKeyed({z:sentinel,a:2}).then(o=>{dictResult=o;});"
        "Promise.try(()=>sentinel)===sentinel;", "true");
    run_check(vm, "Promise keyed result after drain",
        "[Object.getPrototypeOf(dictResult)===null,Object.keys(dictResult).join(','),"
        "dictResult.z,dictResult.a].join('|');", "true|z,a|7|2");

    run_check(vm, "Native constructor results preserve the derived prototype",
        "class Bytes extends Uint8Array {tag=3; #x=5; get sum(){return this.#x+this[0];}}"
        "class Store extends ArrayBuffer {tag=11;}"
        "class Task extends Function {}"
        "var bytes=new Bytes([7,8]), store=new Store(12), task=new Task('return 9');"
        "Object.defineProperty(bytes,'1',{value:14});"
        "[bytes instanceof Bytes,bytes instanceof Uint8Array,bytes.tag,bytes.sum,bytes[1],"
        "Reflect.defineProperty(bytes,'-0',{value:6}),Object.keys(bytes).join(','),"
        "store instanceof Store,store.byteLength,store.tag,task instanceof Task,task()].join('|');",
        "true|true|3|12|14|false|0,1,tag|true|12|11|true|9");

    run_check(vm, "Date+Error subclass",
        "var d = new Date(Date.UTC(2026, 0, 15, 12, 30, 0));"
        "class MyErr extends Error { constructor(m){ super(m); this.code = 404; } }"
        "var e = new MyErr('not found');"
        "[d.toISOString(), d.getUTCFullYear(), e instanceof Error, e instanceof MyErr, e.code, e.message].join('|');",
        "2026-01-15T12:30:00.000Z|2026|true|true|404|not found");

    /* Multi-VM isolation check */
    XjsVm *vm2 = xjs_vm_create(&cfg);
    xjs_install_stdlib(vm2);
    run_check(vm2, "Multi-VM isolation",
        "var r = /hi/i; var d = new Date(0); [r.test('HI'), d.toISOString(), new TypeError('x').name].join('|');",
        "true|1970-01-01T00:00:00.000Z|TypeError");
    xjs_vm_destroy(vm2);

    /* Real Aster builtin JS execution test with minimal mock host */
    run_check(vm, "Aster mock host setup",
        "globalThis.window = globalThis; globalThis.self = globalThis;"
        "globalThis.setTimeout = function(fn){ return 1; }; globalThis.clearTimeout = function(){};"
        "globalThis.performance = { now: function(){ return 0; } };"
        "class Event { constructor(t, o){ this.type = t; this.bubbles = !!(o&&o.bubbles); this.cancelable = !!(o&&o.cancelable); this.defaultPrevented = false; } preventDefault(){ this.defaultPrevented = true; } }"
        "class EventTarget { constructor(){ this._ls = {}; } addEventListener(t,f){ (this._ls[t]=this._ls[t]||[]).push(f); if(this._observe)this._observe(this); } removeEventListener(t,f){ if(this._ls[t]) this._ls[t]=this._ls[t].filter(x=>x!==f); if(this._observe)this._observe(this); } dispatchEvent(e){ var l=this._ls[e.type]||[]; l.forEach(f=>f.call(this,e)); return !e.defaultPrevented; } }"
        "class DOMException extends Error { constructor(msg, name){ super(msg||''); this.name = name||'Error'; } }"
        "globalThis.Event = Event; globalThis.EventTarget = EventTarget; globalThis.DOMException = DOMException;"
        "globalThis.__mock_helpers = {"
        "  observeListeners: function(t, refresh){ t._observe = refresh; },"
        "  listenerCount: function(t, types){ return (t._ls && t._ls[types[0]]) ? t._ls[types[0]].length : 0; },"
        "  dispatchActivation: function(t, e){ t.dispatchEvent(e); },"
        "  installHandler: function(proto, name){},"
        "  setAbortHooks: function(h){ globalThis.__abortHooks = h; }"
        "};"
        "'ok';",
        "ok");

    XjsVal abort_factory = eval_aster_builtin_file(vm, "/Volumes/disk-ultra/dev/aster/Aster/src/script/abort.js");
    XjsVal helpers = xjs_get_global(vm, "__mock_helpers");
    XjsVal hooks_out = xjs_undefined();
    XjsStatus ast = xjs_call(vm, abort_factory, xjs_undefined(), 1, &helpers, &hooks_out);
    if (ast != XJS_OK) {
        XjsVal es = xjs_to_string(vm, xjs_get_exception(vm));
        size_t el = 0; const char *em = xjs_as_cstr(vm, es, &el);
        fprintf(stderr, "[FAIL] abort.js factory call: status=%d exc=%.*s\n", (int)ast, (int)el, em ? em : "");
        exit(1);
    }
    XjsVal mat_factory = eval_aster_builtin_file(vm, "/Volumes/disk-ultra/dev/aster/Aster/src/script/matrix.js");
    XjsVal dummy_parse = xjs_undefined();
    const char *dp_src = "(function(){ return [1,0,0,1,0,0]; })";
    xjs_eval(vm, dp_src, strlen(dp_src), &dummy_parse);
    ast = xjs_call(vm, mat_factory, xjs_undefined(), 1, &dummy_parse, &hooks_out);
    if (ast != XJS_OK) {
        XjsVal es = xjs_to_string(vm, xjs_get_exception(vm));
        size_t el = 0; const char *em = xjs_as_cstr(vm, es, &el);
        fprintf(stderr, "[FAIL] matrix.js factory call: status=%d exc=%.*s\n", (int)ast, (int)el, em ? em : "");
        exit(1);
    }

    /* Actually exercise the loaded Aster builtins! */
    run_check(vm, "Aster AbortController+DOMMatrix live test",
        "var ac = new AbortController(); var fired = 0;"
        "ac.signal.addEventListener('abort', function(){ fired++; });"
        "ac.abort('bye');"
        "var mat = new DOMMatrix().translate(5, 10).scale(2);"
        "[ac.signal.aborted, ac.signal.reason, fired, mat.a, mat.e, mat.f].join('|');",
        "true|bye|1|2|5|10");

    xjs_vm_destroy(vm);
    printf("\nALL STDLIB + ASTER BUILTIN EXECUTION TESTS PASSED!\n");
    return 0;
}
