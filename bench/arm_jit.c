/*
 * XJS Engine
 * bench/arm_jit.c    2026-12-29
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

/* Measures one xjs_eval per fresh C VM. Includes compilation and OSR. */
#define _POSIX_C_SOURCE 200809L
#include "xjs.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

typedef struct {
    const char *name;
    const char *script;
    double expected;
} Case;

static const Case cases[] = {
    {"global-fib", "function fib(n){return n<=1?n:fib(n-1)+fib(n-2)}fib(30);", 832040},
    {"iife-fib", "(function(){function fib(n){return n<=1?n:fib(n-1)+fib(n-2)}"
                 "return fib(30)})();", 832040},
    {"lcg", "(function(){let v=123;for(let i=0;i<1000000;i++)"
            "v=(v*1103515245+12345)&0x7fffffff;return v})()", 2085175296},
    {"global-lcg", "let v=123;for(let i=0;i<1000000;i++)"
                   "v=(v*1103515245+12345)&0x7fffffff;v;", 2085175296},
    {"f64-rem", "(function(){let acc=0.0;for(let i=0;i<48;i++){let v=(i+1)*0.37;"
                "for(let r=0;r<8000;r++){v=(v*1.00013+0.17)%100.0;acc+=v*0.01}}"
                "return acc})()", 188563.67105853133},
    {"int", "(function(){let a=0;for(let i=0;i<1000000;i++)a+=i&7;return a;})();", 3500000},
    {"f64", "(function(){let a=0.0;for(let i=0;i<500000;i++)a+=0.03*i;return a;})();",
            3749992499.9999995}
};

static int poll(void *opaque) {
    ++*(unsigned *)opaque;
    return 0;
}

static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec * 1e-6;
}

static int measure(const Case *c, int mode) {
    static const char *const modes[] = {"interp", "jit", "guarded"};
    XjsVm *vm = xjs_vm_create(NULL);
    if (!vm) return 1;
    if (!mode) xjs_set_jit_enabled(vm, false);
    unsigned ticks = 0;
    if (mode != 1) xjs_set_interrupt_handler(vm, poll, &ticks);
    XjsVal out = xjs_undefined();
    double start = now_ms();
    XjsStatus status = xjs_eval(vm, c->script, strlen(c->script), &out);
    double elapsed = now_ms() - start;
    XjsJitStats stats;
    xjs_jit_stats(vm, &stats);
    double value = xjs_is_number(out) ? xjs_as_f64(out) : -1;
    printf("%s %s %.3f %.17g %u %u %u %u %u\n", c->name, modes[mode], elapsed, value,
           stats.entries, stats.loops, stats.bailouts, stats.poll_exits, ticks);
    int failed = status != XJS_OK || value != c->expected ||
                 xjs_jit_enabled(vm) != (mode != 0) || (!ticks != (mode == 1)) ||
                 (mode && !stats.entries && !stats.loops);
    if (failed) fprintf(stderr, "%s %s failed (status %d)\n", c->name, modes[mode], status);
    xjs_vm_destroy(vm);
    return failed;
}

int main(void) {
    int failed = 0;
    puts("case mode ms value entries loops bailouts poll_exits callbacks");
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        for (int mode = 0; mode < 3; ++mode) failed |= measure(&cases[i], mode);
    }
    return failed;
}
