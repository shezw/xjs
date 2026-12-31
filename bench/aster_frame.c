/*
 * XJS Engine
 * bench/aster_frame.c    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

/* Single-threaded, headless Aster viewer only. Link both engines separately
 * with the same GNU ld --wrap flags. A call can re-enter the engine through
 * a binding. Only charge its outer interval, including synchronous DOM work. */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "quickjs.h"

typedef uint64_t Ns;

typedef struct {
    Ns end, pump, render, wait, js, longest, outside;
    unsigned pumps, calls, jobs, evals, collections;
} Frame;

static Frame frames[1024], current;
static Ns start, phase_start;
static unsigned depth, count, overflow;
static int in_pump;

static Ns now(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) abort();
    return (Ns)t.tv_sec * UINT64_C(1000000000) + t.tv_nsec;
}

static Ns enter(void) {
    return ++depth == 1 && start ? now() : 0;
}

static void leave(Ns begin, unsigned *counter) {
    --depth;
    if (!begin) return;
    Ns duration = now() - begin;
    ++*counter;
    current.js += duration;
    if (!in_pump) current.outside += duration;
    if (duration > current.longest) current.longest = duration;
}

extern JSValue __real_JS_Call(JSContext *, JSValueConst, JSValueConst, int, JSValueConst *);
extern JSValue __real_JS_Eval(JSContext *, const char *, size_t, const char *, int);
extern JSValue __real_JS_EvalFunction(JSContext *, JSValue);
extern int __real_JS_ExecutePendingJob(JSRuntime *, JSContext **);
extern void __real_JS_RunGC(JSRuntime *);

JSValue __wrap_JS_Call(JSContext *ctx, JSValueConst fn, JSValueConst recv, int argc, JSValueConst *argv) {
    Ns begin = enter();
    JSValue v = __real_JS_Call(ctx, fn, recv, argc, argv);
    leave(begin, &current.calls);
    return v;
}

JSValue __wrap_JS_Eval(JSContext *ctx, const char *s, size_t len, const char *filename, int flags) {
    Ns begin = enter();
    JSValue v = __real_JS_Eval(ctx, s, len, filename, flags);
    leave(begin, &current.evals);
    return v;
}

JSValue __wrap_JS_EvalFunction(JSContext *ctx, JSValue fn) {
    Ns begin = enter();
    JSValue v = __real_JS_EvalFunction(ctx, fn);
    leave(begin, &current.evals);
    return v;
}

int __wrap_JS_ExecutePendingJob(JSRuntime *rt, JSContext **ctx) {
    Ns begin = enter();
    int result = __real_JS_ExecutePendingJob(rt, ctx);
    leave(result ? begin : 0, &current.jobs);
    return result;
}

void __wrap_JS_RunGC(JSRuntime *rt) {
    Ns begin = enter();
    __real_JS_RunGC(rt);
    leave(begin, &current.collections);
}

/* The headless loop has three sequential phases. Positive events open
 * an interval and negative events close it. Omit the launch paint. */
void xjs_probe_phase(int event) {
    if (!start) return;
    if (event > 0) {
        in_pump = event == 1;
        phase_start = now();
        return;
    }
    Ns elapsed = now() - phase_start;
    switch (event) {
        case -1:
            in_pump = 0;
            current.pump += elapsed;
            ++current.pumps;
            break;
        case -2:
            current.render += elapsed;
            break;
        case -3:
            current.wait += elapsed;
            break;
    }
}

static void report(void) {
    Ns prev = start;
    for (unsigned i = 0; i < count; ++i) {
        const Frame *f = &frames[i];
        fprintf(stderr, "GAP %u %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %u %u %u %u %u\n",
                i + 1, (f->end - start) * 1e-6, (f->end - prev) * 1e-6,
                f->pump * 1e-6, f->render * 1e-6, f->wait * 1e-6, f->js * 1e-6,
                f->longest * 1e-6, f->outside * 1e-6, f->pumps, f->calls, f->jobs, f->evals, f->collections);
        prev = f->end;
    }
    fprintf(stderr, "WINDOW %u %u\n", count, overflow);
}

void xjs_probe_paint(int changed) {
    if (!start) {
        if (atexit(report)) abort();
        start = now();
    } else if (changed) {
        if (count == sizeof(frames) / sizeof(frames[0])) {
            ++overflow;
            return;
        }
        current.end = now();
        frames[count++] = current;
        current = (Frame){0};
    }
}
