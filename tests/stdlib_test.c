/*
 * XJS Engine — ES2022+ Stdlib & Aster Builtin Execution Verification Harness
 * projects/xjs/tests/stdlib_test.c
 */
#include "xjs.h"
#include "xjs_stdlib.h"
#include <assert.h>
#include <math.h>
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
    /* Draining jobs may collect and reuse an unrooted result slot. */
    xjs_pin(vm, out);
    if (xjs_drain_microtasks(vm) != XJS_OK) {
        fprintf(stderr, "[FAIL] %s during microtask drain\n", name);
        exit(1);
    }
    XjsVal s = xjs_to_string(vm, out);
    size_t l = 0; const char *got = xjs_as_cstr(vm, s, &l);
    if (!got || strcmp(got, expected) != 0) {
        fprintf(stderr, "[FAIL] %s: expected '%s', got '%.*s'\n", name, expected, (int)l, got ? got : "<null>");
        exit(1);
    }
    xjs_unpin(vm, out);
    printf("[PASS] %s => %s\n", name, expected);
}

static XjsVal eval_aster_builtin_file(XjsVm *vm, const char *root, const char *file) {
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s/src/script/%s", root, file);
    if (n < 0 || (size_t)n >= sizeof(path)) {
        fprintf(stderr, "[FAIL] ASTER_ROOT path too long\n");
        exit(1);
    }
    FILE *f = fopen(path, "rb");
    if (!f || fseek(f, 0, SEEK_END)) { perror(path); exit(1); }
    long sz = ftell(f);
    if (sz < 0 || fseek(f, 0, SEEK_SET)) { perror(path); exit(1); }
    char *buf = malloc((size_t)sz + 1);
    if (!buf || fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        fprintf(stderr, "[FAIL] Cannot read %s\n", path);
        exit(1);
    }
    buf[sz] = '\0';
    fclose(f);

    XjsVal fn = xjs_undefined();
    XjsStatus st = xjs_eval(vm, buf, (size_t)sz, &fn);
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

/* Keep the full Unicode workload within the default embedding budget.
   The C string stays valid while pinned, including across an explicit collection. */
static void test_long_strings(void) {
    XjsConfig cfg = { .memory_limit = 8 * 1024 * 1024 };
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    xjs_install_stdlib(vm);
    const char code[] =
        "(function(){const block=String.fromCodePoint(...Array(10000).fill(0x1F600));"
        "let s='';for(let i=0;i<105;i++)s+=block;"
        "if(s.length!==2100000||s.codePointAt(0)!==128512||!/^\\p{Emoji}+$/u.test(s))throw 1;"
        "return s;})()";
    XjsVal out;
    if (xjs_eval(vm, code, sizeof code - 1, &out) != XJS_OK || !xjs_is_string(out)) {
        fprintf(stderr, "[FAIL] Large UTF-16 construction or match\n");
        exit(1);
    }
    xjs_pin(vm, out);
    xjs_gc_collect(vm);
    size_t len = 0;
    const char *p = xjs_as_cstr(vm, out, &len);
    if (!p || len != 4200000 || p[len] != 0) {
        fprintf(stderr, "[FAIL] UTF-16 to UTF-8 conversion under budget\n");
        exit(1);
    }
    for (size_t i = 0; i < len; i += 4) {
        if (memcmp(p + i, "\xF0\x9F\x98\x80", 4)) {
            fprintf(stderr, "[FAIL] UTF-8 bytes at %zu\n", i);
            exit(1);
        }
    }
    xjs_gc_collect(vm);
    XjsStats st;
    xjs_stats(vm, &st);
    assert(st.peak_bytes <= cfg.memory_limit && !st.oom_triggered);
    assert(xjs_as_cstr(vm, out, &len) == p && len == 4200000);
    printf("[stdlib] UTF-16 to UTF-8 peak=%zu B collections=%u\n", st.peak_bytes, st.gc_runs);
    xjs_unpin(vm, out);
    xjs_vm_destroy(vm);
}

/* Round-trip every half encoding. Exercise both sides of each midpoint
   to catch an unintended binary64 -> binary32 -> binary16 conversion. */
static void test_half_precision(void) {
    for (unsigned word = 0; word <= 0xffff; ++word) {
        double value = xjs_half_to_float((uint16_t)word);
        if ((word & 0x7fff) > 0x7c00) {
            if (!isnan(value)) abort();
        } else if (xjs_float_to_half(value) != word) abort();
        if (word < 0x7c00) {
            double next = word == 0x7bff ? 65536.0 : xjs_half_to_float((uint16_t)(word + 1));
            double mid = (value + next) / 2;
            if (xjs_float_to_half(mid) != word + (word & 1) ||
                xjs_float_to_half(nextafter(mid, value)) != word ||
                xjs_float_to_half(nextafter(mid, next)) != word + 1) abort();
        }
    }
    puts("[OK] Float16 encodings and rounding boundaries");
}

static void test_aster_builtins(XjsVm *vm, const char *root) {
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

    XjsVal abort_factory = eval_aster_builtin_file(vm, root, "abort.js");
    XjsVal helpers = xjs_get_global(vm, "__mock_helpers");
    XjsVal hooks_out = xjs_undefined();
    XjsStatus ast = xjs_call(vm, abort_factory, xjs_undefined(), 1, &helpers, &hooks_out);
    if (ast != XJS_OK) {
        XjsVal es = xjs_to_string(vm, xjs_get_exception(vm));
        size_t el = 0; const char *em = xjs_as_cstr(vm, es, &el);
        fprintf(stderr, "[FAIL] abort.js factory call: status=%d exc=%.*s\n", (int)ast, (int)el, em ? em : "");
        exit(1);
    }
    XjsVal mat_factory = eval_aster_builtin_file(vm, root, "matrix.js");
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
}

int main(void) {
    test_half_precision();
    test_long_strings();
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

    run_check(vm, "Raw JSON validation and branding",
        "(function(){const s='1234567890123456789',r=JSON.rawJSON(s);let n=0;"
        "for(const invalid of ['{}','[]',' 1','1 ','','1,2']){"
        "try{JSON.rawJSON(invalid);}catch(e){if(e instanceof SyntaxError)n++;}"
        "}"
        "return [n,Object.isFrozen(r),Object.getPrototypeOf(r)===null,JSON.isRawJSON(r),"
        "JSON.isRawJSON(new Proxy(r,{})),JSON.isRawJSON({rawJSON:s}),JSON.stringify({n:r})].join('|');})()",
        "6|true|true|true|false|false|{\"n\":1234567890123456789}");

    run_check(vm, "JSON proxies and replacer keys",
        "(function(){const a=new Proxy([1,2],{get(t,k){if(k==='1')return 8;return t[k];}});"
        "let err=0;"
        "try{JSON.stringify(new Proxy({},{ownKeys(){throw 47;}}));}catch(e){err=e;}"
        "return [JSON.stringify(a),err,JSON.stringify({x:1,2:4},[Object(2),Object('x')])].join('|');})()",
        "[1,8]|47|{\"2\":4,\"x\":1}");

    run_check(vm, "Reviver redefining subsequent fields",
        "(function(){const a=JSON.parse('{\"a\":1,\"b\":2,\"c\":3}',function(k,v){"
        "if(k==='a') Object.defineProperty(this,'b',{configurable:false,writable:false});"
        "if(k==='b') return 42;"
        "if(k==='c') return undefined;"
        "return v;"
        "});return JSON.stringify(a);})()",
        "{\"a\":1,\"b\":2}");

    run_check(vm, "Group keys and entry iterator close",
        "(function(){const key={},parts=Object.groupBy([1,2,3],v=>v%2?'__proto__':'even');"
        "const map=Map.groupBy([1,2,3],v=>v%2?key:1);let closed=0;"
        "function* it(){try{yield ['x',1];yield 2;}finally{closed++;}}"
        "try{Object.fromEntries(it());}catch(e){if(e instanceof TypeError)closed++;}"
        "return [Object.getPrototypeOf(parts)===null,parts.__proto__,map.get(key),closed,"
        "Object.fromEntries([['__proto__',34]]).__proto__].join('|');})()",
        "true|1,3|1,3|2|34");

    run_check(vm, "Descriptor staging and enumeration",
        "(function(){const o={},p={get a(){delete this.b;return 1;},b:2};let caught=0;"
        "try{Object.defineProperties(o,{x:{value:1},y:{get:1}});}catch(e){if(e instanceof TypeError)caught++;}"
        "const src={get a(){delete this.b;return 4;},b:5};"
        "return [caught,Object.hasOwn(o,'x'),Object.entries(p),JSON.stringify(Object.assign({},src))].join('|');})()",
        "1|false|a,1|{\"a\":4}");

    run_check(vm, "Prototype properties and literal fields",
        "(function(){let seen=0;const get=function(){return this.x;};"
        "Object.prototype.__defineSetter__('xx',function(v){seen+=v;});"
        "try{const a={xx:3,x:5},p={};p.__defineGetter__('y',get);"
        "const b={__proto__:p,x:7};b.xx=4;"
        "return [a.xx,seen,b.y,b.__lookupGetter__('y')===get].join('|');"
        "}finally{delete Object.prototype.xx;}})()",
        "3|4|7|true");

    run_check(vm, "Seal a proxy and freeze a non-empty view",
        "(function(){const ops=[],target={x:1},p=new Proxy(target,{"
        "preventExtensions(o){ops.push(1);return Reflect.preventExtensions(o);},"
        "ownKeys(o){ops.push(2);return Reflect.ownKeys(o);},"
        "defineProperty(o,k,d){ops.push(3);return Reflect.defineProperty(o,k,d);}"
        "});"
        "Object.seal(p);"
        "const a=new Uint8Array(1);let err=false;"
        "try{Object.freeze(a);}catch(e){err=e instanceof TypeError;}"
        "return [ops.join(''),Object.isSealed(target),Object.isFrozen(target),"
        "Reflect.defineProperty(p,'x',{configurable:true}),err,Object.isExtensible(a)].join('|');})()",
        "123|true|false|false|true|false");

    run_check(vm, "String.raw reads and coerces segments in order",
        "(function(){let log='';const tpl={get raw(){log+='r';return {"
        "get length(){log+='l';return 2.9;},get 0(){log+='a';return 'X';},"
        "get 1(){log+='b';return 'Y';}};}};"
        "const x=String.raw(tpl,{toString(){log+='s';return '!';}},Symbol());"
        "return x+'|'+log+'|'+String.raw`a\\n${'x'}\\t`;})()",
        "X!Y|rlasb|a\\nx\\t");

    run_check(vm, "String Unicode context and normalization",
        "(function(){let s='AΣ\\u0301.Α ΣΣ! Σ';"
        "return [s.toLowerCase(),'ßﬁ'.toUpperCase(),'İ'.toLocaleLowerCase(),"
        "'𐐀'.toLocaleLowerCase(),'e\\u0301'.normalize(),'\\uFB03'.normalize('NFKC'),"
        "'Å'.normalize('NFD').length,'\\uD800'.normalize('NFKD').charCodeAt(0),"
        "'a\\x00b'.localeCompare('a\\x00c')<0,'Å'.localeCompare('A\\u030A')].join('|');})()",
        "aσ́.α σς! σ|SSFI|i̇|𐐨|é|ffi|2|55296|true|0");

    run_check(vm, "String CreateHTML and legacy aliases",
        "(function(){return ['<&'.link('a\"b\"'),'T'.bold(),'x'.fontsize('1'),"
        "''.trimLeft===''.trimStart,''.trimRight===''.trimEnd].join('|');})()",
        "<a href=\"a&quot;b&quot;\"><&</a>|<b>T</b>|<font size=\"1\">x</font>|true|true");

    run_check(vm, "String coercion and normalization errors",
        "(function(){let n=0;for(let f of [()=>''.normalize('NFC\\x00'),()=>''.normalize(5),"
        "()=>''.toUpperCase.call(Symbol()),()=>String.raw({raw:[Symbol()]}),"
        "()=>''.localeCompare(Symbol()),()=>''.repeat(Symbol())]){"
        "try{f();}catch(e){n+=e instanceof TypeError?1:e instanceof RangeError?10:0;}}return n;})()",
        "24");

    run_check(vm, "computed update coerces key once",
        "(function(){let n=0,o={a:2},k={toString(){n++;return n===1?'a':'b'}};"
        "o[k]+=2;"
        "return [o.a,n,typeof o.b,typeof k].join('|');})()",
        "4|1|undefined|object");

    run_check(vm, "symbol keys survive updates",
        "(function(){let n=0,s=Symbol(),o={[s]:7},k={[Symbol.toPrimitive](hint){if(hint!=='string')throw 0;n++;return s}};"
        "let a=o[k]++,b=++o[k],c=(o[k]&&=4),d=(o[k]?" "?=9);"
        "return [n,o[s],a,b,c,d,typeof k].join('|');})()",
        "4|4|7|9|4|4|object");

    run_check(vm, "nullish references do not coerce keys",
        "(function(){let s='',k={toString(){s+='k';return 'x'}};"
        "function key(){s+='i';return k}function rhs(){s+='v';return 42}"
        "try{null[key()]=rhs()}catch(e){s+='c'}"
        "try{null[key()]+=rhs()}catch(e){s+='c'}"
        "try{delete (void 0)[key()]}catch(e){s+='c'}"
        "return s;})()",
        "ivcicic");

    run_check(vm, "global descriptor writes and accessor replacement",
        "(function(){let log='';"
        "globalThis.xjsGlobalAccessor=5;"
        "Object.defineProperty(globalThis,'xjsGlobalAccessor',{get(){log+='g';return 8},set(x){log+=x},configurable:true});"
        "xjsGlobalAccessor=4;let x=xjsGlobalAccessor;"
        "delete globalThis.xjsGlobalAccessor;"
        "return [x,log,typeof xjsGlobalAccessor].join('|');})()",
        "8|4g|undefined");

    run_check(vm, "script and eval global descriptors",
        "var xjsScriptVar=1;eval('var xjsEvalVar=2;function xjsEvalFn(){return 3}');"
        "[Object.getOwnPropertyDescriptor(globalThis,'xjsScriptVar').configurable,"
        "Object.getOwnPropertyDescriptor(globalThis,'xjsEvalVar').configurable,"
        "delete xjsScriptVar,delete xjsEvalVar,xjsEvalFn(),delete xjsEvalFn,typeof xjsEvalVar].join('|')",
        "false|true|false|true|3|true|undefined");

    run_check(vm, "failed global function declaration leaves no earlier var",
        "var xjsEvalError;try{eval('var xjsUncreated;function NaN(){}')}"
        "catch(e){xjsEvalError=e.name}"
        "[xjsEvalError,Object.hasOwn(globalThis,'xjsUncreated')].join('|')",
        "TypeError|false");

    run_check(vm, "immutable global writes",
        "(function(){NaN=3;undefined=4;Infinity=0;"
        "try{(function(){'use strict';Infinity=9})()}catch(e){return [NaN!==NaN,typeof undefined,Infinity,e.name].join('|')}"
        "return 'miss';})()",
        "true|undefined|Infinity|TypeError");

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

    run_check(vm, "DataView 64-bit coercion and byte order",
        "(function(){const a=new DataView(new ArrayBuffer(11),1);"
        "a.setBigInt64(1,-256n);const le=a.getBigUint64(1,true);"
        "let log='';try{a.setBigUint64({valueOf(){log+='i';return 20;}},{valueOf(){log+='v';return 1;}});}catch(e){log+=e.name;}"
        "a.setBigUint64(1,'18446744073709551621',true);"
        "return [le,a.getBigInt64(1,true),a.getUint8(1),a.getUint8(8),log].join('|');})()",
        "72057594037927935|5|5|0|ivTypeError");

    run_check(vm, "Float16 typed view and unaligned DataView",
        "(function(){const a=new Float16Array([3,-0,NaN,-1,0,1.0004882812500002]);"
        "const sorted=a.toSorted(), d=new DataView(a.buffer);"
        "d.setFloat16(1,65520);const r=d.getFloat16(1);d.setFloat16(1,-0,true);"
        "return [a.byteLength,a.BYTES_PER_ELEMENT,sorted[0],Object.is(sorted[1],-0),Object.is(sorted[2],0),sorted[3],sorted[5],r,Object.is(-0,d.getFloat16(1,true)),a.slice(3).map(x=>x*2).join()].join('|');})()",
        "12|2|-1|true|true|1.0009765625|NaN|Infinity|true|-2,0,2.001953125");

    run_check(vm, "Uint8Array codecs and short targets",
        "(function(){const a=Uint8Array.fromHex(\"C7eFF2\"),b=Uint8Array.fromBase64(\"x-_y\",{alphabet:\"base64url\"});"
        "const c=new Uint8Array([1,2,3,4,5]),r=c.subarray(1).setFromBase64(\" Zm9v YmFy\");"
        "const d=Uint8Array.of(255).toBase64({omitPadding:true});"
        "return [a.toBase64({alphabet:\"base64url\"}),b.toHex(),r.read,r.written,c.toHex(),d].join('|');})()",
        "x-_y|c7eff2|5|3|01666f6f05|/w");

    run_check(vm, "Uint8Array valid prefix and padding errors",
        "(function(){let log=\"\";const a=new Uint8Array(5);"
        "try{a.setFromBase64(\"MjYyZh==\",{lastChunkHandling:\"strict\"});}catch(e){log+=e.name;}"
        "try{a.setFromHex(\"abzz\");}catch(e){log+=e.name;}"
        "const b=a.subarray(4);const r=b.setFromBase64(\"Qg-== \",{alphabet:\"base64url\"});"
        "const s=b.setFromBase64(\"YQ=\",{lastChunkHandling:\"stop-before-partial\"});"
        "return [a.toHex(),log,r.read,r.written,s.read,s.written].join('|');})()",
        "ab36320000|SyntaxErrorSyntaxError|0|0|0|0");

    run_check(vm, "Uint8Array hex length is in UTF-16 code units",
        "(function(){const a=Uint8Array.of(255,255);let log=\"\";"
        "try{a.setFromHex(\"ab\\u00e0c\");}catch(e){log+=e.name;}"
        "try{new Uint8Array(0).setFromHex(\"0\\ud83d\\ude00\");}catch(e){log+=e.name;}"
        "return [a.toHex(),log].join('|');})()",
        "abff|SyntaxErrorSyntaxError");

    run_check(vm, "Resizable buffers with fixed and tracking views",
        "(function(){const b=new ArrayBuffer(12,{maxByteLength:24});"
        "const a=new Uint16Array(b,4),f=new DataView(b,4,6),v=a.subarray(1);"
        "f.setUint8(0,12);f.setUint8(4,22);b.resize(7);"
        "let err;try{f.getUint8(0);}catch(e){err=e.name;}"
        "const before=[a.length,v.byteOffset,v.length,f.byteOffset,f.byteLength,err];"
        "b.resize(16);return before.concat([a.length,v.length,f.byteOffset,f.byteLength,f.getUint8(0),f.getUint8(4)]).join('|');})()",
        "1|6|0|0|0|TypeError|6|5|4|6|12|0");

    run_check(vm, "Transfer rechecks and restores bounds after conversions",
        "(function(){const b=new ArrayBuffer(10,{maxByteLength:24}),v=new Uint8Array(b,4);"
        "b.resize(0);const w=v.subarray({valueOf(){b.resize(8);return 1;}});"
        "w[0]=99;const c=b.transfer(16),d=c.transferToFixedLength();"
        "return [b.detached,b.resizable,v.length,w.length,c.detached,d.byteLength,d.resizable,new Uint8Array(d)[4]].join('|');})()",
        "true|true|0|0|true|16|false|99");

    run_check(vm, "Immutable buffer metadata, coercions and JIT stores",
        "(function(){const a=new Uint8Array([1,2,3,4]), f=new Uint8Array(a.buffer.sliceToImmutable());"
        "function put(v,i){v[i]=42;}"
        "for(let i=0;i<5000;i++) put(a,i&3);"
        "put(f,1);let log='';try{(function(){'use strict';f[2]=1;})();}catch(e){log+=e.name;}"
        "try{new DataView(f.buffer).setUint8({valueOf(){log+='!';return 0;}},4);}catch(e){log+=e.name;}"
        "return [log,f.join(),Reflect.set(f,'0',5),Object.getOwnPropertyDescriptor(f,'2').writable,f.buffer.immutable].join('|');})()",
        "TypeErrorTypeError|1,2,3,4|false|false|true");

    run_check(vm, "Growable shared storage keeps aliases and its brand",
        "(function(){const b=new SharedArrayBuffer(8,{maxByteLength:24}), a=new Int32Array(b),v=new DataView(b,4);"
        "a[1]=321;b.grow(16);let err;try{b.grow(0);}catch(e){err=e.name;}"
        "const c=b.slice(4,12);return [b.growable,c instanceof SharedArrayBuffer,c.growable,v.byteLength,a.length,a[2],new Int32Array(c)[0],err].join('|');})()",
        "true|true|false|12|4|0|321|RangeError");

    run_check(vm, "Atomics operations recheck bounds after coercion",
        "(function(){const b=new ArrayBuffer(12,{maxByteLength:16}),a=new Int32Array(b),f=new Int32Array(b,4,2);"
        "a[0]=7;let log='';try{Atomics.add(f,0,{valueOf(){b.resize(6);return 9;}});}catch(e){log+=e.name;}"
        "try{Atomics.load(a,{valueOf(){b.resize(3);return 0;}});}catch(e){log+=e.name;}"
        "b.resize(4);return log+'|'+Atomics.load(a,0);})()",
        "TypeErrorRangeError|7");

    run_check(vm, "Atomics signed wrap, big words and nonblocking agent",
        "(function(){const a=new Int8Array([126]),b=new BigUint64Array(new SharedArrayBuffer(8));"
        "const i=new Int32Array(new SharedArrayBuffer(4));i[0]=1;let log='';"
        "try{Atomics.wait(i,0,0,0);}catch(e){log+=e.name;}"
        "return [log,Atomics.add(a,0,3),Atomics.compareExchange(a,0,-127,-1),a[0],Atomics.store(b,0,-1n),Atomics.add(b,0,2n),b[0],Atomics.waitAsync(i,0,-1,0).value,Atomics.waitAsync(i,0,1,0).value].join('|');})()",
        "TypeError|126|-127|-1|-1|18446744073709551615|1|not-equal|timed-out");

    run_check(vm, "ArrayBuffer+TypedArray+DataView",
        "var ab = new ArrayBuffer(16);"
        "var dv = new DataView(ab);"
        "dv.setUint32(0, 0x11223344, false);"
        "dv.setFloat32(4, 3.5, true);"
        "var u8 = new Uint8Array(ab, 0, 4);"
        "var sub = u8.subarray(1, 3);"
        "[ArrayBuffer.isView(u8), u8.join(','), sub.join(','), dv.getFloat32(4, true), u8.slice(0,2).join(',')].join('|');",
        "true|17,34,51,68|34,51|3.5|17,34");

    run_check(vm, "Array traversal snapshots length but observes mutations",
        "(()=>{const seen=[];const base={1:4};"
        "const a=Object.assign(Object.create(base),{0:1,2:7,length:3});"
        "const p=new Proxy(a,{has(t,k){seen.push('h'+k);return k in t;},"
        "get(t,k){seen.push('g'+k);return t[k];}});"
        "const b=Array.prototype.map.call(p,(v,i)=>{if(!i){delete a[2];a[3]=8;a.length=4;}return v*2;});"
        "return [seen.join(','),b.length,b.join(),2 in b].join('|');})()",
        "glength,h0,g0,h1,g1,h2|3|2,8,|false");

    run_check(vm, "Sparse species, spread, flatten and copying methods",
        "(()=>{class Sub extends Array{static get [Symbol.species](){collectNow();return Array;}}"
        "const a=new Sub(3);a[1]=4;"
        "const b=a.concat({[Symbol.isConcatSpreadable]:true,length:2,0:[9]});"
        "const c=b.flatMap(v=>{collectNow();return [v,v];});"
        "return [b instanceof Sub,b.length,0 in b,4 in b,c.flat().join(),"
        "a.with(-1,6).join(),0 in a.toReversed(),a.toSpliced(1,1,8).join(),"
        "b.reduceRight((s,v)=>{collectNow();return {n:s.n+Number(v)};},{n:0}).n].join('|');})()",
        "false|5|false|false|4,4,9,9|,4,6|true|,8,|13");

    run_check(vm, "Stable sort across GC and rejected writes",
        "(()=>{const a=[{k:1,i:3},{k:0,i:4},{k:1,i:5},,undefined];"
        "a.sort((x,y)=>{collectNow();return x.k-y.k;});"
        "let failures=0;const p=new Proxy([1,2],{set(){return false;}});"
        "for(const f of [()=>p.reverse(),()=>p.fill(3),()=>p.unshift(0)])"
        "try{f();}catch(e){if(e instanceof TypeError)failures++;}"
        "return [a[0].i,a[1].i,a[2].i,3 in a,4 in a,failures].join('|');})()", "4|3|5|true|false|3");

    run_check(vm, "Indexed fast paths respect inherited setters and fixed length",
        "(()=>{let seen=0;Object.defineProperty(Array.prototype,'0',{set(x){seen+=x;},configurable:true});"
        "const target=[];target.push(4);delete Array.prototype[0];"
        "const result=[];Object.defineProperty(result,'length',{writable:false});"
        "const a=[1];a.constructor={[Symbol.species]:function(){return result;}};"
        "let caught=false;try{a.map(x=>x);}catch(e){caught=e instanceof TypeError;}"
        "return [seen,target.length,Object.hasOwn(target,0),caught,result.length].join('|');})()",
        "4|1|false|true|0");

    run_check(vm, "TypedArray source observes a modified iterator next",
        "(()=>{const p=Object.getPrototypeOf([].values());const next=p.next;const items=[1,2,3];"
        "p.next=function(){return items.length?{value:items.pop()}:{done:true};};"
        "try{return Uint8Array.from([0]).join();}finally{p.next=next;}})()", "3,2,1");

    run_check(vm, "TypedArray.from collection, construction and mapper order",
        "(()=>{let log='';function C(n){collectNow();log+='C'+n;return new Int16Array(n);}"
        "function* values(){log+='a';yield 2;log+='b';yield 3;log+='e';}"
        "const src={get length(){log+='L';return 2;},get 0(){log+='a';return 2;},get 1(){log+='b';return 3;}};"
        "function map(x,i){collectNow();log+='m'+i;return this.scale*x+i;}"
        "const a=Int16Array.from.call(C,values(),map,{scale:4});"
        "const b=Int16Array.from.call(C,src,map,{scale:5});"
        "return [log,a.join(),b.join()].join('|');})()", "abeC2m0m1LC2am0bm1|8,13|10,16");

    run_check(vm, "TypedArray overlapping copies, conversions and content checks",
        "(()=>{const a=Uint8Array.of(1,2,3,4,5,6,7,8);"
        "const b=new Uint16Array(a.buffer);b.set(a.subarray(1,5));"
        "const c=BigInt64Array.of(-1n,2n,3n);c.set(c.subarray(0,2),1);"
        "let log='';try{b.set({get length(){log+='L';return 5;},get 0(){log+='X';}},Infinity);}"
        "catch(e){log+=e.name;}"
        "try{b.set(new BigInt64Array(0));}catch(e){log+=e.name;}"
        "return [b.join(),c.join(),log,new Uint8ClampedArray([0.5,1.5,2.5,3.5,254.5]).join()].join('|');})()",
        "2,3,4,5|-1,-1,2|LRangeErrorTypeError|0,2,2,4,254");

    run_check(vm, "TypedArray species and shared subarray",
        "(()=>{class View extends Uint8Array{static get [Symbol.species](){collectNow();return Uint8Array;}}"
        "const a=new View([1,2,3,4]);const sub=a.subarray(-3,-1);const part=a.slice(-3,-1);"
        "sub[1]=8;return [sub.buffer===a.buffer,part.buffer===a.buffer,sub.byteOffset,"
        "part instanceof View,part.join(),a.join()].join('|');})()", "true|false|1|false|2,3|1,2,8,4");

    run_check(vm, "TypedArray numeric order, signed zeros, BigInts and NaN payloads",
        "(()=>{const a=new Float32Array(64);a.fill(4);a.set([0,-0,-3,Infinity,-Infinity]);"
        "const bits=new Uint32Array(a.buffer);bits[8]=0xffc00003;bits[10]=0x7fc00008;"
        "const sorted=a.toSorted();const view=new Uint32Array(sorted.buffer);"
        "const big=BigInt64Array.of(3n,-4n,-9223372036854775808n,2n).sort();"
        "return [Object.is(a[0],0),sorted[0],sorted[1],Object.is(sorted[2],-0),Object.is(sorted[3],0),"
        "sorted[61],view[62]===bits[8],view[63]===bits[10],big.join()].join('|');})()",
        "true|-Infinity|-3|true|true|Infinity|true|true|-9223372036854775808,-4,2,3");

    run_check(vm, "Array.fromAsync closes sync input on rejected value",
        "var fromLog='',fromValues='';"
        "function* rejectItem(){try{yield Promise.reject(31);}finally{fromLog+='c';}}"
        "Array.fromAsync(rejectItem()).catch(e=>{fromLog+=e;});"
        "Array.fromAsync({0:Promise.resolve(7),1:4,length:2},async(v,i)=>v+i)"
        ".then(a=>{fromValues=a.join();});fromLog;", "");
    run_check(vm, "Array.fromAsync after drain", "[fromLog,fromValues].join('|');", "c31|7,5");

    run_check(vm, "Weak references kept through jobs",
        "var weakRefs, weakSeen='';"
        "(()=>{let m=new WeakMap(),a={},s=Symbol('k'),t=new Uint8Array(1);"
        "m.set(a,s);m.set(s,t);m.set(t,a);"
        "weakRefs=[a,s,t].map(v=>new WeakRef(v));})();"
        "queueMicrotask(()=>{collectNow();weakSeen=weakRefs.map(r=>typeof r.deref()).join();});"
        "weakRefs.length;", "3");
    xjs_gc_collect(vm);
    run_check(vm, "Weak references after host GC",
        "[weakSeen,weakRefs.every(r=>r.deref()===undefined)].join('|');", "object,symbol,object|true");

    run_check(vm, "Shared captures and symbol keys survive collection",
        "var gcReaders,gcKeys,gcRefs;"
        "(()=>{let box={n:3},a=Symbol('a'),b=Symbol('b');"
        "gcReaders=[()=>box.n, v=>{box={n:v}}];"
        "gcRefs=[new WeakRef(a),new WeakRef(b)];"
        "gcKeys={[a]:1,get [b](){return 2},tail:3};})();gcRefs.length;", "2");
    xjs_gc_collect(vm);
    run_check(vm, "Live symbol keys retain data and accessor properties",
        "(()=>{let [a,b]=gcRefs.map(w=>w.deref());let n=gcReaders[0]();"
        "gcReaders[1](7);let r=[n,gcKeys[a],gcKeys[b]];delete gcKeys[a];delete gcKeys[b];"
        "return r.join('|')})();", "3|1|2");
    xjs_gc_collect(vm);
    run_check(vm, "Deleted symbol keys release targets and shared captures stay current",
        "[gcReaders[0](),gcRefs.every(w=>w.deref()===undefined)].join('|');", "7|true");

    run_check(vm, "Branded collection methods and weak keys",
        "(function(){let n=0;const wm=new WeakMap(),k=Symbol(),m=new Map();"
        "for(const f of [()=>wm.set(Symbol.for('x'),1),()=>new WeakRef(Symbol.for('x')),"
        "()=>Map.prototype.has.call(wm,k),()=>Set.prototype.add.call(m,2),"
        "()=>m.keys().next.call(new Set().keys())]){"
        "try{f();}catch(e){if(e instanceof TypeError)n++;}"
        "}"
        "wm.getOrInsertComputed(k,x=>{collectNow();return x===k?3:0;});"
        "return [n,wm.get(k),wm.has(0),wm.delete(0)].join('|');})()",
        "5|3|false|false");

    run_check(vm, "Set snapshots, live traversal and iterator closing",
        "(function(){const a=new Set([1,2]),b={size:2,has(v){collectNow();a.delete(2);return v===1;},"
        "*keys(){a.add(3);yield 4;yield 4;yield 1;}};"
        "const diff=a.difference(b),sym=a.symmetricDifference(b);"
        "return [[...diff],[...sym],[...a]].join('|');})()",
        "2|4|1,3");

    run_check(vm, "Collection adder overrides and iterator errors",
        "(function(){let closed=false,calls=0;class Custom extends Map{set(k,v){calls++;return super.set(k,v);}}"
        "const m=new Custom([{0:3,1:7}]);let err;"
        "function* pairs(){try{yield {get 0(){throw 4;}};}finally{closed=true;throw 5;}}"
        "try{new Map(pairs());}catch(e){err=e;}"
        "Object.defineProperty(m,'size',{value:17});"
        "return [closed,err,calls,m.size,m.get(3)].join('|');})()",
        "true|4|1|17|7");

    run_check(vm, "Iterator chaining across GC",
        "(function(){const xs=Iterator.from([1,2,3]).map((v,i)=>{collectNow();return {v,i};})"
        ".filter(x=>{collectNow();return x.v!==2;}).flatMap(x=>[x.v,x.i]);"
        "return xs.drop(1).take(3).join();})()",
        "0,3,2");

    run_check(vm, "Nested iterator closing and error precedence",
        "(function(){let log='';"
        "function* src(){try{yield 1;yield 2;}finally{collectNow();log+='s';throw Error('outer');}}"
        "function* inner(v){try{yield v;yield v+1;}finally{collectNow();log+='i';throw Error('inner');}}"
        "const it=src().flatMap(inner);const n=it.next().value;let error;"
        "try{it.return();}catch(e){error=e.message;}"
        "return [n,log,error,it.next().done].join('|');})()",
        "1|is|inner|true");

    run_check(vm, "Iterator zip and zipKeyed modes",
        "(function(){function* values(){collectNow();yield 1;collectNow();yield 2;}"
        "const rows=Iterator.zipKeyed({a:values(),b:[9],c:undefined},{mode:'longest',padding:{b:5}}).toArray();"
        "let strict;try{Iterator.zip([values(),[1]],{mode:'strict'}).toArray();}catch(e){strict=e.name;}"
        "return [Object.getPrototypeOf(rows[0])===null,JSON.stringify(rows),strict].join('|');})()",
        "true|[{\"a\":1,\"b\":9},{\"a\":2,\"b\":5}]|TypeError");

    run_check(vm, "Iterator windows, chunks and terminal helpers",
        "(function(){const xs=Iterator.concat([1,2],[3,4,5]).windows(3).toArray();"
        "const cs=[1,2,3].values().chunks(2).toArray();"
        "return [xs.map(x=>x.join('')).join(),cs.map(x=>x.join('')).join(),[1,NaN].values().includes(NaN),"
        "Iterator.from('ab').find(x=>x==='b')].join('|');})()",
        "123,234,345|12,3|true|b");

    run_check(vm, "Frozen disposable stack, move and reentry",
        "(()=>{const log=[],s=Object.freeze(new DisposableStack());"
        "s.defer(()=>log.push('end'));"
        "s.adopt(4,function(v){'use strict';log.push(this===undefined?v:-1);collectNow();});"
        "s.use({[Symbol.dispose](){log.push(1);collectNow();t.dispose();}});"
        "const t=s.move();t.dispose();let error;"
        "try{s.use(null);}catch(e){error=e.name;}"
        "return [log.join(),s.disposed,t.disposed,error,Reflect.ownKeys(s).length].join('|');})()",
        "1,4,end|true|true|ReferenceError|0");
    run_check(vm, "Disposable stack error chain",
        "(()=>{const s=new DisposableStack();s.defer(()=>{throw 1;});s.defer(()=>{throw 2;});"
        "s.defer(()=>{throw 3;});try{s.dispose();}catch(e){"
        "return [e.name,e.error,e.suppressed.error,e.suppressed.suppressed].join('|');}})()",
        "SuppressedError|1|2|3");
    run_check(vm, "Async disposal and ignored sync return",
        "var disposalLog=[];(async()=>{await using s=new AsyncDisposableStack();"
        "s.defer(async()=>{disposalLog.push('a');collectNow();await 0;disposalLog.push('b');});"
        "s.use({[Symbol.dispose](){disposalLog.push('s');return {then(){throw 7;}};}});"
        "s.adopt(4,async x=>{disposalLog.push(x);collectNow();await 0;disposalLog.push(5);});"
        "})().then(()=>disposalLog.push('done'),e=>disposalLog.push(e));disposalLog.join();", "4");
    run_check(vm, "Async disposal after drain", "disposalLog.join()", "4,5,s,a,b,done");

    run_check(vm, "Character builder gets all arguments before conversion",
        "(function(){const values=Array(10000).fill(65);let log='';"
        "values[0]={valueOf(){log+='v';collectNow();return 66}};"
        "Object.defineProperty(values,'9999',{get(){log+='g';collectNow();return 67}});"
        "const s=Reflect.apply(String.fromCodePoint,null,values);"
        "values[0]=0x110000;try{String.fromCodePoint.apply(null,values)}catch(e){log+=e.name}"
        "return [log,s.length,s[0],s[9999],s.charAt({valueOf(){collectNow();return 1}})].join('|');})()",
        "gvgRangeError|10000|B|C|A");

    run_check(vm, "UTF-16 prefixes, hash keys and GC",
        "(function(){const a=Array(1023).fill(0x4e2d);a.push(0xd83d);"
        "const s=String.fromCharCode(...a),t=s+'\\ude00',u=s+'\\ude03';collectNow();"
        "const m=new Map([[s,1],[t,2],[u,3]]),prefix='中'.repeat(1023);"
        "const o={[t]:7};collectNow();return [s.length,t.codePointAt(1023),u.codePointAt(1023),"
        "m.get(prefix+'\\ud83d'),m.get(prefix+'😀'),m.get(prefix+'😃'),o[prefix+'😀'],t.endsWith('😀')].join('|');})()",
        "1024|128512|128515|1|2|3|7|true");

    run_check(vm, "URI octets, delimiters and surrogate handling",
        "(function(){const s=unescape('%uD83D%uDE00'),raw='%2f%3F%23';"
        "return [encodeURI(s+'?/'),encodeURIComponent('\\x00%/'),decodeURI(raw),decodeURIComponent(raw),"
        "escape(s+'\\ud800'),unescape('%zz%FF').charCodeAt(3),decodeURI('%EF%BF%BD').charCodeAt(0)].join('|');})()",
        "%F0%9F%98%80?/|%00%25%2F|%2f%3F%23|/?#|%uD83D%uDE00%uD800|255|65533");

    run_check(vm, "URIError rejects malformed encodings",
        "(function(){let n=0;for(let s of ['%','%0x','%C0%80','%E0%A0','%ED%A0%80','%F4%90%80%80']){"
        "try{decodeURIComponent(s)}catch(e){if(e instanceof URIError&&Error.isError(e))n++}}"
        "try{encodeURI('\\ud800')}catch(e){if(e instanceof URIError)n++}"
        "try{encodeURI({toString(){throw 7}})}catch(e){n+=e}return n;})()",
        "14");

    run_check(vm, "Error internal slots survive stack shadowing and collection",
        "(function(){class E extends Error{}const e=new E('test'),f=Object.create(e),p=new Proxy(e,{});"
        "const a=e.stack;let r=[Error.isError(e),Error.isError(f),Error.isError(p),Object.prototype.toString.call(e),"
        "typeof a,Object.hasOwn(e,'stack')];e.stack='override';r.push(e.stack,Object.keys(e).join());delete e.stack;"
        "collectNow();r.push(e.stack===a,f.stack===undefined);try{e.stack=null}catch(x){r.push(x.name)}"
        "return r.join('|');})()",
        "true|false|false|[object Error]|string|false|override|stack|true|true|TypeError");

    run_check(vm, "Number decimal ties, radix, subnormals and range",
        "(function(){return [(1.25).toFixed(1),(9.99).toPrecision(2),(-2.5).toFixed(0),(2.4e-8).toExponential(),"
        "(15.625).toString(2),(-12.375).toString(16),Number.MAX_VALUE.toString(2).length,"
        "Number.MIN_VALUE.toString(2).length,Number(Object(33n)),Number.parseInt===parseInt,"
        "Number.parseFloat===parseFloat].join('|');})()",
        "1.3|10|-3|2.4e-8|1111.101|-c.6|1024|1076|33|true|true");

    run_check(vm, "hot Math and formatting calls follow the live values",
        "(function(){const sin=Math.sin, fmt=Number.prototype.toFixed;"
        "function draw(n){let text='';for(let i=0;i<n;i++){"
        "let x=Math.sin(i*0);text=(x+i).toFixed(1)+'%';}return text;}"
        "let log=[draw(90)],g=0,f=0;"
        "try{Math.sin=function(){f++;return 1;};log.push(draw(90));"
        "Object.defineProperty(Math,'sin',{get(){g++;return sin;},configurable:true});"
        "log.push(draw(90));Number.prototype.toFixed=function(){f++;return 'ok'};"
        "log.push(draw(90));}finally{Object.defineProperty(Math,'sin',{value:sin,writable:true,configurable:true});"
        "Number.prototype.toFixed=fmt;}"
        "log.push(g,f,draw(90));return log.join('|');})()",
        "89.0%|90.0%|89.0%|ok%|180|180|89.0%");

    run_check(vm, "numeric JIT calls preserve conversion, signs, throws and UTF-16 lengths",
        "(function(){let n=0;const arg={valueOf(){n++;return 0}};"
        "function fold(v){let sum=0;for(let i=0;i<100;i++){sum+=Math.pow(2,v);}"
        "return sum;}function fmt(d){let s=0;for(let i=0;i<100;i++){"
        "s+=((-0.125).toFixed(d)+'😀').length;}return s;}"
        "let out=[fold(2),fold(arg),fmt(2),fmt(arg),n];"
        "try{fmt(101)}catch(e){out.push(e.name)}"
        "try{fold({valueOf(){throw 71}})}catch(e){out.push(e)}"
        "try{new Math.sin(2)}catch(e){out.push(e.name)}"
        "function zero(v){let x=0;for(let i=0;i<100;i++)x=Math.sin(v);return 1/x;}"
        "out.push(zero(-0),fmt(2));return out.join('|');})()",
        "400|100|700|400|200|RangeError|71|TypeError|-Infinity|700");

    run_check(vm, "toFixed binary ties, signed zero and scaled integer limits",
        "[(-0).toFixed(2),(-Number.MIN_VALUE).toFixed(4),(0.125).toFixed(2),(-0.125).toFixed(2),"
        "(2.55).toFixed(1),(1.005).toFixed(2),(9.9999).toFixed(2),(2.5).toFixed(),"
        "(4294967295.5).toFixed(0),(429496.7295).toFixed(4),(-429496.7296).toFixed(4),"
        "(0.15625).toFixed(4),(1.125).toFixed(5),(1.1).toFixed(100).length,(1e21).toFixed(3),"
        "Infinity.toFixed(2)].join('|')",
        "0.00|-0.0000|0.13|-0.13|2.5|1.00|10.00|3|4294967296|429496.7295|-429496.7296|"
        "0.1563|1.12500|102|1e+21|Infinity");

    run_check(vm, "toFixed receiver and digit conversion order",
        "(function(){let n=0;const p={valueOf(){n++;return 2}};let a=[new Number(0.625).toFixed(p)];"
        "try{Number.prototype.toFixed.call({},p)}catch(e){a.push(e.name)}"
        "try{Infinity.toFixed(101)}catch(e){a.push(e.name)}"
        "try{(1).toFixed({valueOf(){throw 7}})}catch(e){a.push(e)}"
        "return a.concat(n).join('|')})()",
        "0.63|TypeError|RangeError|7|1");

    run_check(vm, "Math order, half precision and exact cancellation",
        "(function(){let calls=0,closed=0;const x={valueOf(){calls++;return 0}};"
        "const y=Math.max(NaN,x);function* values(){try{yield NaN;yield '1'}finally{closed++}}"
        "try{Math.sumPrecise(values())}catch(e){if(!(e instanceof TypeError))throw e}"
        "return [calls,isNaN(y),closed,Math.sumPrecise([1e308,1e308,-1e308,1,-1e308]),"
        "Object.is(Math.sumPrecise([]),-0),Object.is(Math.round(-0.5),-0),Object.is(Math.min(0,-0),-0),"
        "Math.hypot(Infinity,NaN),Math.f16round(1.00048828125),Math.f16round(1.00146484375)].join('|');})()",
        "1|true|1|1|true|true|true|Infinity|1|1.001953125");

    run_check(vm, "String and tagged template GC roots",
        "(function(){function tag(t){return t;}function site(){return tag`x`;}"
        "let seen=new WeakSet([site()]);collectNow();"
        "let obj={toString(){return 'e'+'\\u0301';}};"
        "let n=String.prototype.normalize.call(obj,{toString(){collectNow();return 'NFC';}});"
        "let r=String.raw({get raw(){return {get length(){collectNow();return 2;},"
        "get 0(){collectNow();return n;},1:'x'};}},{toString(){collectNow();return 'y';}});"
        "let k='abcd'.indexOf({toString(){return 'b'+'c';}},{valueOf(){collectNow();return 0;}});"
        "return [seen.has(site()),r,k].join('|');})()",
        "true|éyx|1");

    run_check(vm, "RegExp active program survives recompile and GC",
        "(function(){let re=/(?<ch>a)/g;let out='aa'.replace(re,function(s,c,offset,text,groups){"
        "re.compile('b','g');collectNow();return c+groups.ch+offset;});"
        "return out+'|'+re.source+'|'+re.lastIndex;})()",
        "aa0aa1|b|0");

    run_check(vm, "Incremental eval constants stay in range",
        "(function(){let saved=eval('/before/');let n=100000;"
        "for(let i=0;i<66000;i++){let k=n+i;if(eval(String(k))!==k)return 'wrong '+k;}"
        "return saved.source+'|'+eval('/after/').source;})()",
        "before|after");

    run_check(vm, "RegExp constructor snapshots before new.target prototype lookup",
        "(function(){const old=/q/;function Target(){}const nt=Object.defineProperty(Target.bind(null),'prototype',{"
        "get(){old.compile('z');collectNow();return RegExp.prototype;}});"
        "return Reflect.construct(RegExp,[old],nt).source+'|'+old.source;})()",
        "q|z");

    run_check(vm, "RegExp static contexts, aliases and invalidation",
        "(function(){/(x)(y)/.test('😀xyz');collectNow();"
        "const first=[RegExp.input,RegExp.$1,RegExp.$2,RegExp.lastMatch,RegExp.lastParen,"
        "RegExp.leftContext,RegExp.rightContext].join('|');"
        "RegExp.$_={toString(){collectNow();return 'new';}};let saved=RegExp.input+'|'+RegExp.$1;"
        "class RX extends RegExp{} new RX('a').exec('ab');"
        "try{RegExp.$1;return 'bad';}catch(e){if(!(e instanceof TypeError))return 'not TypeError';}"
        "'aabb'.match(/(a|b)/g);return first+'|'+saved+'|'+RegExp.$1+'|'+RegExp.leftContext;})()",
        "😀xyz|x|y|xy|y|😀|z|new|x|b|aab");

    run_check(vm, "RegExp replacement ordered getters and GC",
        "(function(){let r=/x/,log='';r.exec=function(){"
        "return {get length(){log+='l';collectNow();return 2;},get 0(){log+='m';return 'X';},"
        "get index(){log+='i';return 1;},get 1(){log+='c';collectNow();return 42;},"
        "get groups(){log+='g';return {get n(){log+='n';collectNow();return 'Y';}};}};};"
        "let s='abc'.replace(r,'$<n>/$1/$&');return [s,log].join('|');})()",
        "aY/42/Xc|lmicgn");

    run_check(vm, "RegExp source escapes actual line terminators",
        "(function(){let seq=['\\n','\\r','\\u2028','\\u2029'];let result='';"
        "for(const x of seq){const a=new RegExp('\\\\'+x);"
        "result+=a.source===new RegExp(x).source&&a.test(x)?'y':'n';}return result;})()",
        "yyyy");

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

    run_check(vm, "Date clipping and expanded years",
        "(function(){const lo=new Date(-8640000000000000),hi=new Date(8640000000000000);"
        "return [lo.toISOString(),hi.toISOString(),Date.parse(lo.toISOString())===+lo,"
        "Date.parse(hi.toISOString())===+hi,new Date(8640000000000001).toJSON(),"
        "new Date(-1.75).toISOString(),Object.is(+new Date(-0),0),Date.parse('-000000-01-01')].join('|');})()",
        "-271821-04-20T00:00:00.000Z|+275760-09-13T00:00:00.000Z|true|true||1969-12-31T23:59:59.999Z|true|NaN");

    run_check(vm, "Date parses local, UTC, and explicit offsets separately",
        "(function(){const epoch=new Date(0),past=new Date(1899,11,31);"
        "return [Date.parse('1970-01-01'),Date.parse('1970-01-01T00:00')===+new Date(1970,0,1),"
        "Date.parse('1970-01-01T05:45:00+05:45'),Date.parse(epoch.toUTCString()),"
        "Date.parse(past.toString())===+past, Date.parse('2023-02-32'),Date.parse('1970-01-01T24:00:00.001Z'),"
        "Date.parse('1970-01-01T00:00:00.1259Z'),Date.UTC(1970,0,213503982336,0,0,0,-18446744073709552000)].join('|');})()",
        "0|true|0|0|true|NaN|NaN|125|34447360");

    run_check(vm, "Date setters snapshot before coercion, normalize and recover",
        "(function(){class D extends Date{}const d=new D(0);Object.freeze(d);"
        "d.setUTCHours({valueOf(){d.setTime(NaN);collectNow();return -1}},59,59,999);let a=d.toISOString();"
        "d.setTime(NaN);d.setUTCFullYear(20,1,29);const b=d.toISOString();"
        "d.setUTCMonth(-1,32);const c=d.toISOString();d.setFullYear(2020,1,29);"
        "return [d instanceof D,a,b,c,d.getFullYear(),d.getMonth(),d.getDate()].join('|');})()",
        "true|1969-12-31T23:59:59.999Z|0020-02-29T00:00:00.000Z|0020-01-01T00:00:00.000Z|2020|1|29");

    run_check(vm, "Date JSON and primitive hooks",
        "(function(){const d=new Date(0);d.valueOf=()=>{throw 1};const copy=new Date(d);"
        "let log='';const x={[Symbol.toPrimitive](hint){log+=hint;return 1},toISOString(){collectNow();return 7}};"
        "let n=Date.prototype.toJSON.call(x);"
        "try{Date.prototype.getTime.call(new Proxy(copy,{}))}catch(e){log+=e.name}"
        "return [n,log, +copy,JSON.stringify([new Date(NaN)]),copy+''===copy.toString(),"
        "Date.prototype.toGMTString===Date.prototype.toUTCString].join('|');})()",
        "7|numberTypeError|0|[null]|true|true");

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

    const char *aster = getenv("ASTER_ROOT");
    if (aster && *aster)
        test_aster_builtins(vm, aster);
    else
        puts("[SKIP] Set ASTER_ROOT for the Aster AbortController and DOMMatrix integration test");

    run_check(vm, "Numeric and descriptor ICs observe changes at one read site",
        "(function(){const p=Number.prototype,o={get other(){return 0},field:8};"
        "function read(x){return x.field}function warm(x){let n=0;for(let i=0;i<400;i++)n+=read(x);return n}"
        "p.field=1;let r=[warm(2),warm(o)];p.field=3;r.push(read(2.5));"
        "Object.defineProperty(p,'field',{configurable:true,get(){'use strict';return typeof this}});"
        "Object.defineProperty(o,'field',{configurable:true,get(){return 4}});collectNow();"
        "r.push(read(2),read(o));delete p.field;delete o.field;"
        "r.push(read(3)===undefined,read(o)===undefined);o.field=5;r.push(read(o));"
        "r.push(read(new Proxy(o,{get(){return 6}})));return r.join('|')})()",
        "400|3200|3|number|4|true|true|5|6");

    run_check(vm, "Inherited method IC observes descriptor and prototype changes",
        "(function(){const base={m(){return 4}},p=Object.create(base);"
        "Object.defineProperty(p,'other',{get(){return 0}});"
        "Object.defineProperty(p,'m',{configurable:true,writable:true,value(){return 1}});"
        "const mid=Object.create(p),o=Object.create(mid);o.tag=3;"
        "function call(x){return x.m()}function warm(x){let v=0;for(let i=0;i<400;i++)v+=call(x);return v}"
        "let r=[warm(o)];p.m=function(){return 2};r.push(call(o));"
        "Object.defineProperty(p,'m',{configurable:true,get(){return this.tag===3?function(){return 3}:null}});"
        "collectNow();r.push(call(o));delete p.m;r.push(call(o));"
        "p.m=function(){return 5};r.push(warm(o));mid.m=function(){return 6};r.push(call(o));"
        "delete mid.m;r.push(call(o));Object.setPrototypeOf(mid,{m(){return 7}});r.push(call(o));"
        "return r.join('|')})()",
        "400|2|3|4|2000|6|5|7");

    run_check(vm, "Inherited data IC rechecks newly added descriptors and retains closures",
        "(function(){const p={x:11,get y(){return 0}},o=Object.create(p);o.tag=1;"
        "function read(){return o.x}let r=[read()];"
        "for(let i=0;i<48;i++)Object.defineProperty(p,'pad'+i,{value:i});"
        "(function(n){Object.defineProperty(p,'x',{configurable:true,get(){return n+this.tag},"
        "set(v){n=v}})})(12);collectNow();r.push(read());o.x=19;collectNow();r.push(read());"
        "Object.defineProperty(p,'x',{configurable:true,value:22});r.push(read());"
        "delete p.x;r.push(read()===undefined);return r.join('|')})()",
        "11|13|20|22|true");

    run_check(vm, "Deep accessor guards recheck each link and strict assignment",
        "(function(){'use strict';let n=0;"
        "const p={get value(){return n},set value(x){n=x}};"
        "const a=Object.create(p),b=Object.create(a),c=Object.create(b),o=Object.create(c);"
        "for(const t of [a,b,c])Object.defineProperty(t,'pad',{get(){return 1}});"
        "function write(x){o.value=x}function read(){return o.value}"
        "let sum=0;for(let i=0;i<96;i++){write(i);sum+=read()}"
        "const r=[n,sum];Object.setPrototypeOf(b,{get value(){return 31}});"
        "try{write(1)}catch(e){r.push(e.name)}r.push(read());Object.setPrototypeOf(b,a);"
        "write(72);collectNow();r.push(read());"
        "Object.defineProperty(a,'value',{configurable:true,value:19});"
        "try{write(21)}catch(e){r.push(e.name)}r.push(read());"
        "delete a.value;write(22);r.push(read());"
        "Object.defineProperty(a,'value',{configurable:true,get(){return 9},set(x){n=x+1}});"
        "write(10);r.push(n,read());delete a.value;"
        "Object.defineProperty(p,'value',{set(x){n=x*3},get(){return n}});"
        "write(8);r.push(read());return r.join('|')})()",
        "95|4560|TypeError|31|72|TypeError|19|22|11|9|24");

    /* Functions with at least 128 ICs reuse a site for the same key. */
    char shared[2048] = "(function(){const a=Object.create({reading:19}),b={};function hit(a,b){";
    for (int i = 0; i < 129; ++i) strcat(shared, "a.extra;");
    strcat(shared, "let x=a.reading;b.reading=3;return [x,a.reading,b.reading].join('|')}return hit(a,b)})()");
    run_check(vm, "An inherited read never becomes an own slot after a shared write",
              shared, "19|19|3");

    run_check(vm, "Cached overflow writes recheck prototype setters and non-writable data",
        "(function(){"
        "const top={k:-1}, p=Object.create(top);"
        "p.a=3;"
        "let seen=0, thrown=0;"
        "function fresh(){const o=Object.create(p);for(let i=0;i<20;i++)o['key'+i]=i;return o}"
        "function write(o,n){'use strict';o.last=n}"
        "let a;"
        "for(let i=0;i<120;i++){a=fresh();write(a,i);write(a,i+1)}"
        "const out=[a.last,a.key18];"
        "Object.defineProperty(top,'last',{set(v){seen+=v},get(){return this.key19},configurable:true});"
        "const b=fresh();write(b,9);write(a,17);"
        "out.push(seen,b.last,a.last,Object.hasOwn(b,'last'));"
        "Object.defineProperty(p,'last',{value:27,writable:false,configurable:true});"
        "try{write(fresh(),8)}catch(e){thrown++}"
        "out.push(thrown,fresh().last);"
        "delete p.last;delete top.last;"
        "const c=fresh();write(c,53);collectNow();"
        "out.push(c.last,c.key19,Object.hasOwn(c,'last'));"
        "Object.defineProperty(c,'last',{set(v){seen+=v},configurable:true});"
        "write(c,12);delete c.last;write(c,16);"
        "out.push(seen,c.last);"
        "return out.join('|')"
        "})()",
        "120|18|9|19|17|false|1|27|53|19|true|21|16");

    run_check(vm, "Field definitions update duplicate keys and bypass inherited setters",
        "(function(){"
        "const o={a:1,b:2,c:3,d:4,e:5,f:6,g:7,h:8,i:9,j:10};"
        "let hits=0;"
        "function make(n){return {a:n,b:1,c:2,d:3,e:4,f:5,g:6,h:7,i:8,j:9,['i']:n,['j']:n+1}}"
        "for(let i=0;i<120;i++)make(i);"
        "Object.defineProperty(Object.prototype,'j',{set(x){hits++},configurable:true});"
        "const a=make(24);delete Object.prototype.j;"
        "const x={...o,i:99,j:14};"
        "return [hits,a.i,a.j,x.i,x.j,Object.keys(a).join(',')].join('|')"
        "})()",
        "0|24|25|99|14|a,b,c,d,e,f,g,h,i,j");

    run_check(vm, "Own IC with distinct prototypes, overflow and shadowing",
        "(function(){let seen=0;const p={x:13},q={x:21};"
        "function make(proto,n){const o=Object.create(proto);"
        "for(let i=0;i<9;i++)o['k'+i]=i;o.x=n;return o;}"
        "const a=make(p,3),b=make(q,5);function read(o){return o.x}"
        "let total=0;for(let i=0;i<400;i++)total+=read(i%2?a:b);"
        "Object.defineProperty(q,'x',{get(){seen++;return this.k8+1}});"
        "let r=[total,read(b),seen];delete a.x;delete b.x;collectNow();"
        "r.push(read(a),read(b),seen);Object.setPrototypeOf(a,q);r.push(read(a),seen);"
        "Object.defineProperty(b,'x',{value:7});r.push(read(b),seen);return r.join('|')})()",
        "1600|5|0|13|9|1|9|2|7|2");

    run_check(vm, "TypedArray length override after warmup",
        "(()=>{function sum(a){let n=0;for(let i=0;i<1000;i++)n+=a.length;return n;}"
        "const a=new Uint8Array(3);const normal=sum(a);"
        "Object.defineProperty(a,'length',{get(){return 7;}});"
        "const own=sum(a);const b=new Uint8Array(3);"
        "Object.defineProperty(Uint8Array.prototype,'length',{get(){return 9;},configurable:true});"
        "const inherited=sum(b);delete Uint8Array.prototype.length;"
        "return [normal,own,inherited,sum(b)].join('|');})()", "3000|7000|9000|3000");

    xjs_vm_destroy(vm);
    puts(aster && *aster ? "ALL STDLIB + ASTER BUILTIN EXECUTION TESTS PASSED!"
                         : "ALL STDLIB TESTS PASSED!");
    return 0;
}
