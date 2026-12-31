/*
 * XJS Engine
 * bench/host_bindings_xjs.c    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

/* Standalone native xjs.h implementation of the 14-case host_bindings suite.
 * Zero dependency on qjs_compat or QuickJS headers/sources. */
#include "xjs.h"
#include "xjs_stdlib.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { ITERATIONS = 7000, SAMPLES = 7 };

static uint16_t panel_class;
static unsigned calls;
static uint32_t digest;
static double position;

static void require(int ok, const char *name) {
    if (!ok) {
        fprintf(stderr, "Native XJS binding check failed for %s\n", name);
        exit(1);
    }
}

static uint64_t now_ns(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) abort();
    return (uint64_t)t.tv_sec * UINT64_C(1000000000) + (uint64_t)t.tv_nsec;
}

static int interrupt_cb(void *opaque) {
    (void)opaque;
    return 0;
}

static bool to_f64_checked(XjsVm *vm, XjsVal v, double *out) {
    if (xjs_is_i32(v)) {
        *out = (double)xjs_as_i32(v);
        return true;
    }
    if (xjs_is_number(v)) {
        *out = xjs_as_f64(v);
        return true;
    }
    XjsVal nv = xjs_to_number(vm, v);
    if (xjs_has_exception(vm)) return false;
    *out = xjs_is_i32(nv) ? (double)xjs_as_i32(nv) : xjs_as_f64(nv);
    return true;
}

static XjsVal visit(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)vm;
    (void)ud;
    (void)self;
    (void)argc;
    (void)argv;
    ++calls;
    return xjs_undefined();
}

static XjsVal point(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud;
    double *p = (double *)xjs_get_native_ptr(vm, self, panel_class);
    double x = 0.0, y = 0.0;
    if (!p || argc != 2 || !to_f64_checked(vm, argv[0], &x) || !to_f64_checked(vm, argv[1], &y)) {
        if (!xjs_has_exception(vm)) xjs_throw(vm, xjs_new_error(vm, 1, "Invalid point call"));
        return xjs_undefined();
    }
    ++calls;
    *p = x + y;
    return xjs_undefined();
}

static XjsVal get_style(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)vm;
    (void)ud;
    (void)argc;
    (void)argv;
    ++calls;
    return self;
}

static XjsVal get_x(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud;
    (void)argc;
    (void)argv;
    double *p = (double *)xjs_get_native_ptr(vm, self, panel_class);
    ++calls;
    if (!p) {
        xjs_throw(vm, xjs_new_error(vm, 1, "Invalid Panel receiver"));
        return xjs_undefined();
    }
    return xjs_f64(*p);
}

static XjsVal set_x(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud;
    double *p = (double *)xjs_get_native_ptr(vm, self, panel_class);
    ++calls;
    if (!p || argc < 1 || !to_f64_checked(vm, argv[0], p)) {
        if (!xjs_has_exception(vm)) xjs_throw(vm, xjs_new_error(vm, 1, "Invalid Panel x write"));
        return xjs_undefined();
    }
    return xjs_undefined();
}

static XjsVal set_label(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud;
    (void)self;
    XjsVal val = argc >= 1 ? argv[0] : xjs_undefined();
    XjsVal sv = xjs_is_string(val) ? val : xjs_to_string(vm, val);
    if (xjs_has_exception(vm)) return xjs_undefined();
    size_t len = 0;
    const char *s = xjs_as_cstr(vm, sv, &len);
    if (!s) return xjs_undefined();
    ++calls;
    for (size_t i = 0; i < len; ++i) digest = digest * 31u + (unsigned char)s[i];
    digest = digest * 31u + (uint32_t)len;
    return xjs_undefined();
}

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

static void def_method(XjsVm *vm, XjsVal proto, const char *name, uint8_t arity, XjsNativeFn fn) {
    XjsVal key = xjs_intern_key(vm, name, strlen(name));
    XjsVal fv = xjs_native_info(vm, xjs_new_native_function(vm, fn, NULL), name, arity);
    require(xjs_obj_define_prop(vm, proto, key, XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE,
                                fv, xjs_undefined(), xjs_undefined()), name);
}

static void def_getset(XjsVm *vm, XjsVal proto, const char *name, XjsNativeFn getter, XjsNativeFn setter) {
    XjsVal key = xjs_intern_key(vm, name, strlen(name));
    XjsVal gv = getter ? xjs_native_info(vm, xjs_new_native_function(vm, getter, NULL), name, 0) : xjs_undefined();
    XjsVal sv = setter ? xjs_native_info(vm, xjs_new_native_function(vm, setter, NULL), name, 1) : xjs_undefined();
    require(xjs_obj_define_prop(vm, proto, key, XJS_PROP_ACCESSOR | XJS_PROP_CONFIGURABLE,
                                xjs_undefined(), gv, sv), name);
}

static void measure(XjsVm *vm, const char *name, unsigned callbacks, const char *body) {
    char source[512];
    int n = snprintf(source, sizeof(source),
                     "(function(n){function add(i){return i+1;}"
                     "let s=0;for(let i=0;i<n;i++){%s}return s+n;})", body);
    require(n > 0 && (size_t)n < sizeof(source), name);
    XjsVal fn = xjs_undefined();
    require(xjs_eval(vm, source, (size_t)n, &fn) == XJS_OK && xjs_is_function(fn), name);
    xjs_pin(vm, fn);
    XjsVal arg = xjs_i32(ITERATIONS);
    uint64_t sorted[SAMPLES];
    char expected[128];
    for (int i = -1; i < SAMPLES; ++i) {
        xjs_gc_collect(vm);
        position = 0;
        calls = digest = 0;
        XjsVal out = xjs_undefined();
        uint64_t start = now_ns();
        XjsStatus st = xjs_call(vm, fn, xjs_undefined(), 1, &arg, &out);
        uint64_t elapsed = now_ns() - start;
        double result = 0.0;
        require(st == XJS_OK && xjs_is_number(out) &&
                to_f64_checked(vm, out, &result) && calls == callbacks * ITERATIONS, name);
        char check[128];
        int size = snprintf(check, sizeof(check), "%.17g/%.17g/%u/%" PRIu32,
                            result, position, calls, digest);
        require(size > 0 && (size_t)size < sizeof(check), name);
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
    xjs_unpin(vm, fn);
}

int main(void) {
    XjsConfig cfg = {.quiet_print = true};
    XjsVm *vm = xjs_vm_create(&cfg);
    require(vm != NULL, "vm");
    xjs_set_jit_enabled(vm, false);
    require(!xjs_jit_enabled(vm), "interpreter");
    xjs_install_stdlib(vm);
    xjs_set_interrupt_handler(vm, interrupt_cb, NULL);

    panel_class = xjs_register_host_class(vm, NULL, NULL, NULL);
    require(panel_class != 0, "class");
    XjsVal proto = xjs_new_object(vm);
    def_method(vm, proto, "visit", 0, visit);
    def_method(vm, proto, "point", 2, point);
    def_getset(vm, proto, "style", get_style, NULL);
    def_getset(vm, proto, "x", get_x, set_x);
    def_getset(vm, proto, "label", NULL, set_label);

    XjsVal receiver = xjs_new_object_proto(vm, proto);
    require(xjs_is_object(receiver), "receiver");
    xjs_obj_set_native(vm, receiver, panel_class, &position);
    require(xjs_get_native_ptr(vm, receiver, panel_class) == &position, "opaque");
    require(xjs_set_global(vm, "c", receiver) &&
            xjs_set_global(vm, "visit",
                xjs_native_info(vm, xjs_new_native_function(vm, visit, NULL), "visit", 1)),
            "global");

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
        measure(vm, cases[i].name, cases[i].callbacks, cases[i].body);

    xjs_vm_destroy(vm);
    return 0;
}
