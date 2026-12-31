/* Compare warmed function calls through the two public embedding APIs.
 * Keep parsing, fixture setup, result checks and GC root setup outside the timer. */
#include "xjs.h"
#include "quickjs.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
    const char *name;
    int iterations, expected;
    const char *source;
} Case;

#define BENCH(setup, body) "(function(){" setup "return function bench(n){" body "};})();"
#define SUM(expr) "let s=0;for(let i=0;i<limit;i++){s+=" expr ";}return s;"
#define READ(cond) BENCH("let a=[];for(let i=0;i<256;i++){if(" cond ")" \
                         "{a[i]={x:i,y:i+1};}else{a[i]={y:i+1,x:i};}}", \
                         "const limit=n;" SUM("a[i&255].x"))

static const Case cases[] = {
    {"parameter bound", 1000000, 3500000,
        BENCH("", "let s=0;for(let i=0;i<n;i++){s+=i&7;}return s;")},
    {"constant bound", 1000000, 3500000, BENCH("", "const limit=n;" SUM("i&7"))},
    {"local recursion", 26, 121393,
        BENCH("", "function fib(x){if(x<2)return x;return fib(x-1)+fib(x-2);}return fib(n);")},
    {"eight calls", 75000, 9561508,
        BENCH("", "const limit=n;function f0(x){return x&255;}"
            "function f1(x){return f0(x);}function f2(x){return f1(x);}"
            "function f3(x){return f2(x);}function f4(x){return f3(x);}"
            "function f5(x){return f4(x);}function f6(x){return f5(x);}"
            "function f7(x){return f6(x);}" SUM("f7(i)"))},
    {"one shape", 250000, 31866936, READ("true")},
    {"alternating", 250000, 31866936, READ("i&1")},
    {"grouped", 250000, 31866936, READ("i<128")},
    {"eight fields deep", 250000, 31866936,
        BENCH("let a=[];for(let i=0;i<256;i++){"
            "a[i]={next:{next:{next:{next:{next:{next:{next:{x:i,y:i+1}}}}}}}};}",
            "const limit=n;" SUM("a[i&255].next.next.next.next.next.next.next.x"))},
    {"reuse object", 100000, 13092320,
        BENCH("", "const limit=n;let p={x:0,y:0};let s=0;for(let i=0;i<limit;i++){"
            "p.x=i&255;p.y=i&7;s+=p.x+p.y;}return s;")},
    {"allocate objects", 100000, 13092320,
        BENCH("", "const limit=n;let s=0;for(let i=0;i<limit;i++){"
            "let p={x:i&255,y:i&7};s+=p.x+p.y;}return s;")},
};

static uint64_t now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * UINT64_C(1000000000) + t.tv_nsec;
}

static int compare(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static void require(int ok, const Case *c, const char *engine) {
    if (!ok) {
        fprintf(stderr, "%s failed on %s\n", c->name, engine);
        exit(1);
    }
}

static uint64_t run_xjs(const Case *c, XjsStats *stats) {
    XjsVm *vm = xjs_vm_create(NULL);
    XjsVal fn, arg = xjs_i32(c->iterations);
    require(vm != NULL, c, "XJS init");
    xjs_set_jit_enabled(vm, false);
    require(!xjs_jit_enabled(vm), c, "XJS interpreter");
    require(xjs_eval(vm, c->source, strlen(c->source), &fn) == XJS_OK &&
            xjs_is_function(fn), c, "XJS eval");
    xjs_pin(vm, fn);
    uint64_t times[5];
    for (int i = -2; i < 5; i++) {
        XjsVal out;
        uint64_t start = now_ns();
        XjsStatus status = xjs_call(vm, fn, xjs_undefined(), 1, &arg, &out);
        uint64_t elapsed = now_ns() - start;
        require(status == XJS_OK && xjs_is_number(out) &&
                (xjs_is_i32(out) ? xjs_as_i32(out) : xjs_as_f64(out)) == c->expected, c, "XJS");
        if (i >= 0) times[i] = elapsed;
    }
    xjs_stats(vm, stats);  /* Includes setup, warmups and all five samples. */
    xjs_unpin(vm, fn);
    xjs_vm_destroy(vm);
    qsort(times, 5, sizeof(*times), compare);
    return times[2];
}

static uint64_t run_qjs(const Case *c) {
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = rt ? JS_NewContext(rt) : NULL;
    require(ctx != NULL, c, "QuickJS init");
    JSValue fn = JS_Eval(ctx, c->source, strlen(c->source), "bench", JS_EVAL_TYPE_GLOBAL);
    require(JS_IsFunction(ctx, fn), c, "QuickJS eval");
    JSValue arg = JS_NewInt32(ctx, c->iterations);
    uint64_t times[5];
    for (int i = -2; i < 5; i++) {
        double result;
        uint64_t start = now_ns();
        JSValue out = JS_Call(ctx, fn, JS_UNDEFINED, 1, &arg);
        uint64_t elapsed = now_ns() - start;
        require(JS_IsNumber(out) && JS_ToFloat64(ctx, &result, out) == 0 &&
                result == c->expected, c, "QuickJS");
        JS_FreeValue(ctx, out);
        if (i >= 0) times[i] = elapsed;
    }
    JS_FreeValue(ctx, arg);
    JS_FreeValue(ctx, fn);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    qsort(times, 5, sizeof(*times), compare);
    return times[2];
}

int main(void) {
    printf("%-18s %9s %9s %9s %12s %8s\n",
           "case", "XJS ms", "QJS ms", "QJS/XJS", "XJS peak B", "XJS GCs");
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        XjsStats stats;
        uint64_t x = run_xjs(&cases[i], &stats);
        uint64_t q = run_qjs(&cases[i]);
        printf("%-18s %9.3f %9.3f %8.2fx %12zu %8u\n", cases[i].name, x / 1e6,
               q / 1e6, (double)q / x, stats.peak_bytes, (unsigned)stats.gc_runs);
    }
    return 0;
}
