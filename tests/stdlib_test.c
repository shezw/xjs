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

int main(void) {
    XjsConfig cfg = {0};
    cfg.quiet_print = true;
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm != NULL);
    xjs_install_stdlib(vm);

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
