/*
 * XJS Engine
 * bench/real_project_bench.c    2026-12-31
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

/*
 * Opt-in Standalone Desktop External Application Bundle Benchmark:
 *   - BENCH_ENGINE_XJS=1: 100% standalone native XJS (`include/xjs.h`, no JIT)
 *   - BENCH_ENGINE_QJS=1: 100% standalone QuickJS `2026-06-04` (`quickjs.h`)
 * Disabled by default. Enable with `make bench-ext-apps ENABLE_EXT_APPS_BENCH=1 XJS_EXT_APPS_DIR=<dir>`.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(__APPLE__)
#include <malloc/malloc.h>
#else
#include <malloc.h>
#endif

#ifndef BENCH_ENGINE_XJS
#define BENCH_ENGINE_XJS 1
#endif
#ifndef BENCH_ENGINE_QJS
#define BENCH_ENGINE_QJS 0
#endif

#ifndef XJS_WITH_EXT_APPS
#define XJS_WITH_EXT_APPS 1
#endif

#if BENCH_ENGINE_XJS
#include "xjs.h"
#include "xjs_stdlib.h"
#else
#include "quickjs.h"
#endif

#include "esp32s3/main/real_app_host.h"

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static uint64_t median_u64(uint64_t *v, size_t n) {
    for (size_t i = 0; i < n; i++) {
        for (size_t j = i + 1; j < n; j++) {
            if (v[j] < v[i]) {
                uint64_t t = v[i];
                v[i] = v[j];
                v[j] = t;
            }
        }
    }
    return v[n / 2u];
}

typedef struct {
    size_t live;
    size_t peak;
} MemTrack;

static size_t ptr_usable(const void *p) {
    if (!p) return 0;
#if defined(__APPLE__)
    return malloc_size(p);
#else
    return malloc_usable_size((void *)p);
#endif
}

#if BENCH_ENGINE_XJS

static void *xjs_trk_alloc(void *ud, size_t sz) {
    MemTrack *m = (MemTrack *)ud;
    void *p = malloc(sz);
    if (!p) return NULL;
    m->live += ptr_usable(p);
    if (m->live > m->peak) m->peak = m->live;
    return p;
}

static void xjs_trk_free(void *ud, void *ptr, size_t old_sz) {
    (void)old_sz;
    if (!ptr) return;
    MemTrack *m = (MemTrack *)ud;
    size_t u = ptr_usable(ptr);
    m->live = (m->live >= u) ? (m->live - u) : 0;
    free(ptr);
}

static void *xjs_trk_realloc(void *ud, void *ptr, size_t old_sz, size_t new_sz) {
    if (!ptr) return xjs_trk_alloc(ud, new_sz);
    if (new_sz == 0) { xjs_trk_free(ud, ptr, old_sz); return NULL; }
    MemTrack *m = (MemTrack *)ud;
    size_t old_u = ptr_usable(ptr);
    void *np = realloc(ptr, new_sz);
    if (!np) return NULL;
    size_t new_u = ptr_usable(np);
    m->live = (m->live >= old_u) ? (m->live - old_u + new_u) : new_u;
    if (m->live > m->peak) m->peak = m->live;
    return np;
}

#else

static void *qjs_trk_malloc(JSMallocState *s, size_t sz) {
    MemTrack *m = (MemTrack *)s->opaque;
    void *p = malloc(sz);
    if (!p) return NULL;
    size_t u = ptr_usable(p);
    s->malloc_count++;
    s->malloc_size += u;
    m->live += u;
    if (m->live > m->peak) m->peak = m->live;
    return p;
}

static void qjs_trk_free(JSMallocState *s, void *p) {
    if (!p) return;
    MemTrack *m = (MemTrack *)s->opaque;
    size_t u = ptr_usable(p);
    s->malloc_count--;
    s->malloc_size -= u;
    m->live = (m->live >= u) ? (m->live - u) : 0;
    free(p);
}

static void *qjs_trk_realloc(JSMallocState *s, void *p, size_t sz) {
    if (!p) return qjs_trk_malloc(s, sz);
    if (sz == 0) { qjs_trk_free(s, p); return NULL; }
    MemTrack *m = (MemTrack *)s->opaque;
    size_t old_u = ptr_usable(p);
    void *np = realloc(p, sz);
    if (!np) return NULL;
    size_t new_u = ptr_usable(np);
    s->malloc_size = s->malloc_size - old_u + new_u;
    m->live = (m->live >= old_u) ? (m->live - old_u + new_u) : new_u;
    if (m->live > m->peak) m->peak = m->live;
    return np;
}

static size_t qjs_trk_usable(const void *p) { return ptr_usable(p); }

#endif

static bool run_single_ext_app(const RaExtAppCase *c, int session_loops,
                               uint64_t *out_boot_ns, uint64_t *out_total_ns,
                               size_t *out_peak_bytes, uint32_t *out_dom_nodes,
                               uint64_t *out_hash) {
    MemTrack mt = {0, 0};
    RaHost h;
    memset(&h, 0, sizeof(h));

#if BENCH_ENGINE_XJS
    RaXjsPropTable pt;
    memset(&pt, 0, sizeof(pt));
    XjsConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.allocator.opaque = &mt;
    cfg.allocator.alloc = xjs_trk_alloc;
    cfg.allocator.realloc = xjs_trk_realloc;
    cfg.allocator.free = xjs_trk_free;
    cfg.memory_limit = 32u * 1024u * 1024u;
    cfg.quiet_print = true;
    h.vm = xjs_vm_create(&cfg);
    if (!h.vm) return false;
    xjs_set_jit_enabled(h.vm, false);
    xjs_install_stdlib(h.vm);
    ra_host_init_dom(&h);
    ra_host_bind_engine(&h, &pt);
#else
    JSMallocFunctions mf = { qjs_trk_malloc, qjs_trk_free, qjs_trk_realloc, qjs_trk_usable };
    h.rt = JS_NewRuntime2(&mf, &mt);
    if (!h.rt) return false;
    JS_SetMemoryLimit(h.rt, 32u * 1024u * 1024u);
    JS_SetMaxStackSize(h.rt, 1024u * 1024u);
    h.ctx = JS_NewContext(h.rt);
    if (!h.ctx) { JS_FreeRuntime(h.rt); return false; }
    ra_host_init_dom(&h);
    ra_host_bind_engine(&h, NULL);
#endif

    ra_host_eval(&h, k_ra_deterministic_rng_js, strlen(k_ra_deterministic_rng_js));
    if (c->init_js && !ra_host_eval(&h, c->init_js, strlen(c->init_js))) {
        ra_host_release_js_refs(&h);
#if BENCH_ENGINE_XJS
        xjs_vm_destroy(h.vm);
#else
        JS_FreeContext(h.ctx);
        JS_FreeRuntime(h.rt);
#endif
        ra_host_destroy_c_memory(&h);
        return false;
    }

    uint64_t t0 = now_ns();
    bool ok = ra_host_eval(&h, (const char *)c->bundle, c->bundle_len);
    uint64_t t1 = now_ns();

    if (ok) {
        for (int s = 0; s < session_loops; s++) {
            if (c->driver_js && !ra_host_eval(&h, c->driver_js, strlen(c->driver_js))) {
                ok = false;
                break;
            }
            for (int f = 0; f < c->timer_steps; f++) {
                if (!ra_host_step_next_timer(&h)) break;
            }
        }
        ra_host_drain_microtasks(&h);
    }
    uint64_t t2 = now_ns();

    uint32_t nodes = 0;
    uint64_t dom_h = UINT64_C(14695981039346656037);
    ra_count_and_hash_dom(h.app_root, &nodes, &dom_h);
    if (h.canvas_ops > 0) {
        dom_h ^= h.canvas_hash;
        dom_h = ra_fnv_i32(dom_h, (int32_t)h.canvas_ops);
    }

    ra_host_release_js_refs(&h);
#if BENCH_ENGINE_XJS
    xjs_vm_destroy(h.vm);
#else
    JS_FreeContext(h.ctx);
    JS_FreeRuntime(h.rt);
#endif
    ra_host_destroy_c_memory(&h);

    *out_boot_ns = t1 - t0;
    *out_total_ns = t2 - t0;
    *out_peak_bytes = mt.peak;
    *out_dom_nodes = nodes;
    *out_hash = dom_h;
    return ok;
}

int main(int argc, char **argv) {
    int samples = 7;
    int loops = 4;
    if (argc >= 2) samples = atoi(argv[1]);
    if (argc >= 3) loops = atoi(argv[2]);
    if (samples < 1) samples = 1;
    if (samples > 15) samples = 15;
    if (loops < 1) loops = 1;

    for (size_t i = 0; i < k_ext_app_case_count; i++) {
        const RaExtAppCase *c = &k_ext_app_cases[i];
        uint64_t boot_s[15], tot_s[15];
        size_t peak = 0;
        uint32_t nodes = 0;
        uint64_t hash = 0;
        {
            uint64_t wb = 0, wt = 0, wh = 0;
            size_t wp = 0;
            uint32_t wn = 0;
            if (!run_single_ext_app(c, loops, &wb, &wt, &wp, &wn, &wh)) {
                fprintf(stderr, "FAIL: %s failed warmup\n", c->name);
                return 1;
            }
        }
        for (int r = 0; r < samples; r++) {
            size_t pk = 0;
            if (!run_single_ext_app(c, loops, &boot_s[r], &tot_s[r], &pk, &nodes, &hash)) {
                fprintf(stderr, "FAIL: %s failed to evaluate\n", c->name);
                return 1;
            }
            if (pk > peak) peak = pk;
        }
        uint64_t med_boot = median_u64(boot_s, (size_t)samples);
        uint64_t med_tot  = median_u64(tot_s, (size_t)samples);
        printf("%s|%.3f|%.3f|%.1f|%u|%016" PRIx64 "\n",
               c->name,
               (double)med_tot / 1e6,
               (double)med_boot / 1e6,
               (double)peak / 1024.0,
               nodes,
               hash);
    }
    return 0;
}
