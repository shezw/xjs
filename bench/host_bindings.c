/*
 * XJS Engine
 * bench/host_bindings.c    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

/* Build this file against either public quickjs.h. Keep DOM, CSS, drawing,
 * parsing, setup and explicit collection outside the timed callbacks. */
#include <quickjs.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { ITERATIONS = 7000, SAMPLES = 7 };
static JSClassID panel;
static unsigned calls;
static uint32_t digest;
static double position;

static void require(int ok, const char *name) {
    if (!ok) {
        fprintf(stderr, "Binding check failed for %s\n", name);
        exit(1);
    }
}

static uint64_t now_ns(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) abort();
    return (uint64_t)t.tv_sec * UINT64_C(1000000000) + t.tv_nsec;
}

static int interrupt(JSRuntime *rt, void *opaque) {
    (void)rt;
    (void)opaque;
    return 0;
}

static JSValue visit(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv) {
    (void)ctx;
    (void)self;
    (void)argc;
    (void)argv;
    ++calls;
    return JS_UNDEFINED;
}

static JSValue point(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv) {
    double *p = JS_GetOpaque2(ctx, self, panel);
    double x, y;
    if (!p || argc != 2 || JS_ToFloat64(ctx, &x, argv[0]) || JS_ToFloat64(ctx, &y, argv[1]))
        return JS_EXCEPTION;
    ++calls;
    *p = x + y;
    return JS_UNDEFINED;
}

static JSValue get_style(JSContext *ctx, JSValueConst self) {
    ++calls;
    return JS_DupValue(ctx, self);
}

static JSValue get_x(JSContext *ctx, JSValueConst self) {
    double *p = JS_GetOpaque2(ctx, self, panel);
    ++calls;
    return p ? JS_NewFloat64(ctx, *p) : JS_EXCEPTION;
}

static JSValue set_x(JSContext *ctx, JSValueConst self, JSValueConst value) {
    double *p = JS_GetOpaque2(ctx, self, panel);
    ++calls;
    return p && !JS_ToFloat64(ctx, p, value) ? JS_UNDEFINED : JS_EXCEPTION;
}

static JSValue set_label(JSContext *ctx, JSValueConst self, JSValueConst value) {
    (void)self;
    size_t len;
    const char *s = JS_ToCStringLen(ctx, &len, value);
    if (!s) return JS_EXCEPTION;
    ++calls;
    for (size_t i = 0; i < len; ++i) digest = digest * 31u + (unsigned char)s[i];
    digest = digest * 31u + (uint32_t)len;
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry members[] = {
    JS_CFUNC_DEF("visit", 0, visit),
    JS_CFUNC_DEF("point", 2, point),
    JS_CGETSET_DEF("style", get_style, NULL),
    JS_CGETSET_DEF("x", get_x, set_x),
    JS_CGETSET_DEF("label", NULL, set_label),
};

static const struct {
    const char *name;
    unsigned callbacks;
    const char *body;
} cases[] = {
    {"arithmetic", 0, "s+=i;"},
    {"local-fn", 0, "s+=add(i);"},
    {"host-fn", 1, "visit(i);"},
    {"method", 1, "c.visit();"},
    {"point", 1, "c.point(i,i+0.25);"},
    {"accessors", 2, "c.x=i+0.25;s+=c.x;"},
    {"get-style", 1, "c.style;"},
    {"set-text", 1, "c.label='1%';"},
    {"style-set", 2, "c.style.label='0.99';"},
    {"fixed", 0, "s+=(i*0.001).toFixed(2).length;"},
    {"concat", 0, "s+=((i%99)+'%').length;"},
    {"three-sets", 5, "c.label='1%';c.style.label='2%';c.style.label='0.99';"},
    {"format", 3, "c.label=(i*.333).toFixed(1)+'%';c.label=i+'%';c.label=(i*.333).toFixed(2);"},
    {"card", 5, "const a=2.89+i*.43,p=50+45*Math.sin(a);"
                "c.label=((p*10|0)/10).toFixed(1)+'%';c.style.label=(p|0)+'%';"
                "c.style.label=(.65+.35*Math.cos(a)).toFixed(2);"},
};

static void measure(JSRuntime *rt, JSContext *ctx, const char *name, unsigned callbacks,
                    const char *body) {
    char source[512];
    int n = snprintf(source, sizeof source, "(function(n){function add(i){return i+1;}"
                     "let s=0;for(let i=0;i<n;i++){%s}return s+n;})", body);
    require(n > 0 && (size_t)n < sizeof source, name);
    JSValue fn = JS_Eval(ctx, source, (size_t)n, "bindings.js", JS_EVAL_TYPE_GLOBAL);
    require(!JS_IsException(fn) && JS_IsFunction(ctx, fn), name);
    JSValue arg = JS_NewInt32(ctx, ITERATIONS);
    uint64_t sorted[SAMPLES];
    char expected[128];
    for (int i = -1; i < SAMPLES; ++i) {
        JS_RunGC(rt);
        position = 0;
        calls = digest = 0;
        uint64_t start = now_ns();
        JSValue out = JS_Call(ctx, fn, JS_UNDEFINED, 1, &arg);
        uint64_t elapsed = now_ns() - start;
        double result = 0;
        require(!JS_IsException(out) && JS_IsNumber(out) &&
                !JS_ToFloat64(ctx, &result, out) && calls == callbacks * ITERATIONS, name);
        JS_FreeValue(ctx, out);
        char check[128];
        int size = snprintf(check, sizeof check, "%.17g/%.17g/%u/%" PRIu32, result, position, calls, digest);
        require(size > 0 && (size_t)size < sizeof check, name);
        if (i < 0) {
            memcpy(expected, check, (size_t)size + 1);
            continue;
        }
        require(!strcmp(expected, check) && elapsed > 0, name);
        int j = i;
        while (j && elapsed < sorted[j - 1]) {
            sorted[j] = sorted[j - 1];
            --j;
        }
        sorted[j] = elapsed;
    }
    printf("%s %" PRIu64 " %s\n", name, sorted[SAMPLES / 2], expected);
    JS_FreeValue(ctx, arg);
    JS_FreeValue(ctx, fn);
}

int main(void) {
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = rt ? JS_NewContext(rt) : NULL;
    require(ctx != NULL, "runtime");
    JS_SetInterruptHandler(rt, interrupt, NULL);
    JS_NewClassID(&panel);
    JSClassDef desc = {.class_name = "Panel"};
    require(!JS_NewClass(rt, panel, &desc), "class");
    JSValue proto = JS_NewObject(ctx);
    require(!JS_IsException(proto) && !JS_SetPropertyFunctionList(ctx, proto, members,
            sizeof members / sizeof *members), "prototype");
    JS_SetClassProto(ctx, panel, proto);
    JSValue receiver = JS_NewObjectClass(ctx, panel);
    require(!JS_IsException(receiver), "receiver");
    JS_SetOpaque(receiver, &position);
    require(JS_GetOpaque(receiver, panel) == &position, "opaque");
    JSValue global = JS_GetGlobalObject(ctx);
    require(JS_SetPropertyStr(ctx, global, "c", receiver) >= 0 &&
            JS_SetPropertyStr(ctx, global, "visit", JS_NewCFunction(ctx, visit, "visit", 1)) >= 0,
            "global");
    JS_FreeValue(ctx, global);
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i)
        measure(rt, ctx, cases[i].name, cases[i].callbacks, cases[i].body);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}
