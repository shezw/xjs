/*
 * XJS Engine
 * bench/esp32s3/main/esp32s3_bench.c    2026-12-30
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
 * Completely standalone single-engine ESP32-S3 benchmark firmware.
 * - BENCH_MODE=xjs      -> Pure standalone XJS (xjs.h + xjs_stdlib.h, ZERO QuickJS)
 * - BENCH_MODE=xjs_core -> Pure standalone XJS core (xjs.h only)
 * - BENCH_MODE=qjs      -> Pure standalone QuickJS 2026-06-04 (quickjs.h, ZERO XJS)
 */

#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(ESP_PLATFORM)
#include "driver/uart.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_private/esp_clk.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/rtc_cntl_reg.h"
#include <malloc.h>
#include <sys/time.h>
#include <time.h>
#else
#include <time.h>
#if defined(__APPLE__)
#include <malloc/malloc.h>
#elif defined(__linux__) || defined(__GLIBC__)
#include <malloc.h>
#endif
#endif

#ifndef BENCH_MODE_NAME
#define BENCH_MODE_NAME "xjs"
#endif
#ifndef BENCH_ENGINE_XJS
#define BENCH_ENGINE_XJS 1
#endif
#ifndef BENCH_HAS_XJS_STDLIB
#define BENCH_HAS_XJS_STDLIB 1
#endif
#ifndef BENCH_ENGINE_QJS
#define BENCH_ENGINE_QJS 0
#endif

#if (BENCH_ENGINE_XJS + BENCH_ENGINE_QJS) != 1
#error "Exactly one standalone engine (BENCH_ENGINE_XJS or BENCH_ENGINE_QJS) must be enabled."
#endif

#if BENCH_ENGINE_XJS
#include "xjs.h"
#if BENCH_HAS_XJS_STDLIB
#include "xjs_stdlib.h"
#endif
#endif

#if BENCH_ENGINE_QJS
#include "quickjs.h"
#endif

#include "bench_cases_mcu.h"
#if BENCH_HAS_XJS_STDLIB || BENCH_ENGINE_QJS
#include "desktop_cases_gen.h"
#if defined(XJS_WITH_EXT_APPS) && XJS_WITH_EXT_APPS
#include "real_app_host.h"
#endif
#endif

enum {
    MCU_SCRIPT_RUNS = 5,
    DESKTOP_SCRIPT_RUNS = 3,
    EXT_APP_RUNS = 3,
    HOT_WARMUPS = 2,
    HOT_SAMPLES = 5,
    BINDING_ITERATIONS = 1000,
    BINDING_SAMPLES = 7,
    XJS_BENCH_FRAMES = 96,
};

static size_t g_sram_budget_bytes;
#if BENCH_HAS_XJS_STDLIB || BENCH_ENGINE_QJS
static char g_log_buf[256];
static size_t g_log_len;
#endif

/* ─── VaporKit Dew V84 Hands-Free UART0 Download Listener (Core 1) ──────── */
#if defined(ESP_PLATFORM)
static void dew_console_task(void *arg) {
    (void)arg;
    char line[128];
    size_t len = 0;
    uint8_t ch = 0;
    for (;;) {
        int r = uart_read_bytes(UART_NUM_0, &ch, 1, pdMS_TO_TICKS(100));
        if (r <= 0) continue;
        if (ch == '\r' || ch == '\n') {
            if (len == 0) continue;
            line[len] = '\0';
            if (!strcmp(line, "download")) {
                printf("[DEW-CMD] entering ROM download mode\r\n");
                fflush(stdout);
                vTaskDelay(pdMS_TO_TICKS(30));
                REG_WRITE(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
                esp_restart();
            } else if (!strcmp(line, "reboot")) {
                printf("[DEW-CMD] reboot\r\n");
                fflush(stdout);
                vTaskDelay(pdMS_TO_TICKS(20));
                esp_restart();
            } else if (!strcmp(line, "status")) {
                printf("STATUS,xjs_bench_%s,esp32s3,240MHz,psram=%zu\r\n",
                       BENCH_MODE_NAME, heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
                fflush(stdout);
            }
            len = 0;
            continue;
        }
        if (len + 1u < sizeof(line)) line[len++] = (char)ch;
    }
}

static void start_dew_console_listener(void) {
    if (!uart_is_driver_installed(UART_NUM_0)) {
        (void)uart_driver_install(UART_NUM_0, 2048, 0, 0, NULL, 0);
    }
    xTaskCreatePinnedToCore(dew_console_task, "dew_cli", 3072, NULL, 2, NULL, 1);
}
#endif

#if BENCH_HAS_XJS_STDLIB || BENCH_ENGINE_QJS
static void reset_log_buf(void) {
    g_log_buf[0] = '\0';
    g_log_len = 0;
}

static void append_log_slice(const char *s, size_t n) {
    if (!s || !n) return;
    if (g_log_len > 0 && g_log_len + 1 < sizeof(g_log_buf)) {
        g_log_buf[g_log_len++] = '\n';
    }
    size_t avail = sizeof(g_log_buf) - 1 - g_log_len;
    if (n > avail) n = avail;
    if (n > 0) {
        memcpy(g_log_buf + g_log_len, s, n);
        g_log_len += n;
    }
    g_log_buf[g_log_len] = '\0';
}
#endif

static uint64_t bench_now_us(void) {
#if defined(ESP_PLATFORM)
    return (uint64_t)esp_timer_get_time();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000) + (uint64_t)ts.tv_nsec / UINT64_C(1000);
#endif
}

static void bench_fail(const char *suite, const char *case_name, const char *detail) {
    printf("\n[BENCH_FAIL] mode=%s suite=%s case=%s detail=%s\n",
           BENCH_MODE_NAME, suite, case_name, detail ? detail : "");
    fflush(stdout);
#if defined(ESP_PLATFORM)
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
#else
    exit(1);
#endif
}

#if BENCH_HAS_XJS_STDLIB || BENCH_ENGINE_QJS
static char *wrap_module_scope(const char *src, size_t *out_len) {
    static const char k_pre[] = "(function(){\"use strict\";\n";
    static const char k_post[] = "\n})();\n";
    size_t slen = strlen(src);
    size_t total = (sizeof(k_pre) - 1) + slen + (sizeof(k_post) - 1);
    char *buf = (char *)malloc(total + 1);
    if (!buf) return NULL;
    memcpy(buf, k_pre, sizeof(k_pre) - 1);
    memcpy(buf + (sizeof(k_pre) - 1), src, slen);
    memcpy(buf + (sizeof(k_pre) - 1) + slen, k_post, sizeof(k_post));
    *out_len = total;
    return buf;
}
#endif

static int cmp_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a;
    uint64_t y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static uint64_t median_u64(uint64_t *vals, size_t n) {
    qsort(vals, n, sizeof(*vals), cmp_u64);
    return vals[n / 2];
}

#if BENCH_HAS_XJS_STDLIB || BENCH_ENGINE_QJS
/* Shared 14-case host_bindings workload table */
static const struct {
    const char *name;
    unsigned callbacks;
    const char *body;
} k_binding_cases[] = {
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

static unsigned g_bind_calls;
static uint32_t g_bind_digest;
static double g_bind_position;
#endif

/* ═══════════════════════════════════════════════════════════════════════════
 * STANDALONE NATIVE XJS IMPLEMENTATION (include/xjs.h ONLY)
 * ═══════════════════════════════════════════════════════════════════════════ */
#if BENCH_ENGINE_XJS

#if BENCH_HAS_XJS_STDLIB
static XjsVal xjs_host_console_log(XjsVm *vm, void *ud, XjsVal this_val, int argc, const XjsVal *argv) {
    (void)ud;
    (void)this_val;
    char line[256];
    size_t pos = 0;
    for (int i = 0; i < argc; i++) {
        if (i > 0 && pos + 1 < sizeof(line)) line[pos++] = ' ';
        XjsVal sv = xjs_is_string(argv[i]) ? argv[i] : xjs_to_string(vm, argv[i]);
        size_t slen = 0;
        const char *sp = xjs_as_cstr(vm, sv, &slen);
        if (sp && slen > 0) {
            size_t avail = sizeof(line) - 1 - pos;
            if (slen > avail) slen = avail;
            memcpy(line + pos, sp, slen);
            pos += slen;
        }
    }
    line[pos] = '\0';
    append_log_slice(line, pos);
    return xjs_undefined();
}

static uint64_t run_engine_script_once(const char *suite, const JsScriptCase *c,
                                       bool allow_oom, bool *out_oom,
                                       uint64_t *out_compile_us, size_t *out_peak_bytes) {
    if (out_oom) *out_oom = false;
    XjsConfig cfg = {0};
    cfg.quiet_print = true;
    cfg.memory_limit = g_sram_budget_bytes;
    XjsVm *vm = xjs_vm_create_with_frames(&cfg, XJS_BENCH_FRAMES);
    if (!vm) bench_fail(suite, c->name, "xjs_vm_create_with_frames OOM");
    xjs_set_jit_enabled(vm, false);
    if (xjs_jit_enabled(vm)) bench_fail(suite, c->name, "JIT must remain disabled");
    xjs_install_stdlib(vm);

    XjsVal console_obj = xjs_new_object(vm);
    xjs_obj_set(vm, console_obj, "log", xjs_new_native_function(vm, xjs_host_console_log, NULL));
    xjs_set_global(vm, "console", console_obj);

    size_t wrapped_len = 0;
    char *wrapped = wrap_module_scope(c->source, &wrapped_len);
    if (!wrapped) bench_fail(suite, c->name, "wrap_module_scope OOM");

    reset_log_buf();
    uint64_t tc0 = bench_now_us();
    XjsVal entry = xjs_undefined();
    XjsStatus st = xjs_compile_script(vm, wrapped, wrapped_len, &entry);
    uint64_t tc1 = bench_now_us();
    free(wrapped);
    if (st != XJS_OK) bench_fail(suite, c->name, xjs_last_error_msg(vm));

    uint64_t t0 = bench_now_us();
    XjsVal out = xjs_undefined();
    st = xjs_eval_compiled(vm, entry, &out);
    if (st == XJS_OK && xjs_has_pending_jobs(vm)) {
        st = xjs_drain_microtasks(vm);
    }
    uint64_t t1 = bench_now_us();

    XjsStats stats = {0};
    xjs_stats(vm, &stats);
    if (out_compile_us) *out_compile_us = tc1 - tc0;
    if (out_peak_bytes) *out_peak_bytes = stats.peak_bytes;

    if (st == XJS_ERR_OOM && allow_oom) {
        if (out_oom) *out_oom = true;
        xjs_vm_destroy(vm);
        return 0;
    }
    if (st != XJS_OK) bench_fail(suite, c->name, xjs_last_error_msg(vm));
    if (c->expected && c->expected[0] && strcmp(g_log_buf, c->expected) != 0) {
        char msg[320];
        snprintf(msg, sizeof(msg), "got '%s', expected '%s'", g_log_buf, c->expected);
        bench_fail(suite, c->name, msg);
    }

    xjs_vm_destroy(vm);
    return (t1 > t0) ? (t1 - t0) : 1;
}

/* ── Native xjs.h Host Bindings Implementation ─────────────────────────── */
static uint16_t g_xjs_panel_class;

static int xjs_interrupt_noop(void *opaque) {
    (void)opaque;
    return 0;
}

static bool xjs_to_f64_fast(XjsVm *vm, XjsVal v, double *out) {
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

static XjsVal xjs_bind_visit(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)vm; (void)ud; (void)self; (void)argc; (void)argv;
    ++g_bind_calls;
    return xjs_undefined();
}

static XjsVal xjs_bind_point(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud;
    double *p = (double *)xjs_get_native_ptr(vm, self, g_xjs_panel_class);
    double x = 0.0, y = 0.0;
    if (!p || argc != 2 || !xjs_to_f64_fast(vm, argv[0], &x) || !xjs_to_f64_fast(vm, argv[1], &y)) {
        if (!xjs_has_exception(vm)) xjs_throw(vm, xjs_new_error(vm, 1, "Invalid point call"));
        return xjs_undefined();
    }
    ++g_bind_calls;
    *p = x + y;
    return xjs_undefined();
}

static XjsVal xjs_bind_get_style(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)vm; (void)ud; (void)argc; (void)argv;
    ++g_bind_calls;
    return self;
}

static XjsVal xjs_bind_get_x(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    double *p = (double *)xjs_get_native_ptr(vm, self, g_xjs_panel_class);
    ++g_bind_calls;
    if (!p) {
        xjs_throw(vm, xjs_new_error(vm, 1, "Invalid Panel receiver"));
        return xjs_undefined();
    }
    return xjs_f64(*p);
}

static XjsVal xjs_bind_set_x(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud;
    double *p = (double *)xjs_get_native_ptr(vm, self, g_xjs_panel_class);
    ++g_bind_calls;
    if (!p || argc < 1 || !xjs_to_f64_fast(vm, argv[0], p)) {
        if (!xjs_has_exception(vm)) xjs_throw(vm, xjs_new_error(vm, 1, "Invalid Panel x write"));
        return xjs_undefined();
    }
    return xjs_undefined();
}

static XjsVal xjs_bind_set_label(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud; (void)self;
    XjsVal val = argc >= 1 ? argv[0] : xjs_undefined();
    XjsVal sv = xjs_is_string(val) ? val : xjs_to_string(vm, val);
    if (xjs_has_exception(vm)) return xjs_undefined();
    size_t len = 0;
    const char *s = xjs_as_cstr(vm, sv, &len);
    if (!s) return xjs_undefined();
    ++g_bind_calls;
    for (size_t i = 0; i < len; ++i) g_bind_digest = g_bind_digest * 31u + (unsigned char)s[i];
    g_bind_digest = g_bind_digest * 31u + (uint32_t)len;
    return xjs_undefined();
}

static void xjs_def_method(XjsVm *vm, XjsVal proto, const char *name, uint8_t arity, XjsNativeFn fn) {
    XjsVal key = xjs_intern_key(vm, name, strlen(name));
    XjsVal fv = xjs_native_info(vm, xjs_new_native_function(vm, fn, NULL), name, arity);
    if (!xjs_obj_define_prop(vm, proto, key, XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE,
                             fv, xjs_undefined(), xjs_undefined())) {
        bench_fail("bind14", name, "xjs_def_method failed");
    }
}

static void xjs_def_getset(XjsVm *vm, XjsVal proto, const char *name, XjsNativeFn getter, XjsNativeFn setter) {
    XjsVal key = xjs_intern_key(vm, name, strlen(name));
    XjsVal gv = getter ? xjs_native_info(vm, xjs_new_native_function(vm, getter, NULL), name, 0) : xjs_undefined();
    XjsVal sv = setter ? xjs_native_info(vm, xjs_new_native_function(vm, setter, NULL), name, 1) : xjs_undefined();
    if (!xjs_obj_define_prop(vm, proto, key, XJS_PROP_ACCESSOR | XJS_PROP_CONFIGURABLE,
                             xjs_undefined(), gv, sv)) {
        bench_fail("bind14", name, "xjs_def_getset failed");
    }
}

static void run_bindings_suite(void) {
    printf("\n========================================================================================================\n");
    printf(" [Suite 3] 14-Case Native Host Bindings (xjs.h native, %d iterations x %d samples)\n",
           BINDING_ITERATIONS, BINDING_SAMPLES);
    printf("========================================================================================================\n");

    XjsConfig cfg = {.quiet_print = true, .memory_limit = g_sram_budget_bytes};
    XjsVm *vm = xjs_vm_create_with_frames(&cfg, XJS_BENCH_FRAMES);
    if (!vm) bench_fail("bind14", "init", "xjs_vm_create_with_frames OOM");
    xjs_set_jit_enabled(vm, false);
    xjs_install_stdlib(vm);
    xjs_set_interrupt_handler(vm, xjs_interrupt_noop, NULL);

    g_xjs_panel_class = xjs_register_host_class(vm, NULL, NULL, NULL);
    XjsVal proto = xjs_new_object(vm);
    xjs_def_method(vm, proto, "visit", 0, xjs_bind_visit);
    xjs_def_method(vm, proto, "point", 2, xjs_bind_point);
    xjs_def_getset(vm, proto, "style", xjs_bind_get_style, NULL);
    xjs_def_getset(vm, proto, "x", xjs_bind_get_x, xjs_bind_set_x);
    xjs_def_getset(vm, proto, "label", NULL, xjs_bind_set_label);

    XjsVal receiver = xjs_new_object_proto(vm, proto);
    xjs_obj_set_native(vm, receiver, g_xjs_panel_class, &g_bind_position);
    if (xjs_get_native_ptr(vm, receiver, g_xjs_panel_class) != &g_bind_position) {
        bench_fail("bind14", "init", "native opaque mismatch");
    }
    xjs_set_global(vm, "c", receiver);
    xjs_set_global(vm, "visit", xjs_native_info(vm, xjs_new_native_function(vm, xjs_bind_visit, NULL), "visit", 1));

    for (size_t idx = 0; idx < sizeof(k_binding_cases) / sizeof(k_binding_cases[0]); ++idx) {
        const char *name = k_binding_cases[idx].name;
        unsigned callbacks = k_binding_cases[idx].callbacks;
        char source[512];
        int n = snprintf(source, sizeof(source),
                         "(function(n){function add(i){return i+1;}"
                         "let s=0;for(let i=0;i<n;i++){%s}return s+n;})",
                         k_binding_cases[idx].body);
        XjsVal fn = xjs_undefined();
        if (xjs_eval(vm, source, (size_t)n, &fn) != XJS_OK || !xjs_is_function(fn)) {
            bench_fail("bind14", name, xjs_last_error_msg(vm));
        }
        xjs_pin(vm, fn);
        XjsVal arg = xjs_i32(BINDING_ITERATIONS);
        uint64_t sorted[BINDING_SAMPLES];
        char expected[128];
        for (int i = -1; i < BINDING_SAMPLES; ++i) {
            xjs_gc_collect(vm);
            g_bind_position = 0.0;
            g_bind_calls = 0;
            g_bind_digest = 0;
            XjsVal out = xjs_undefined();
            uint64_t t0 = bench_now_us();
            XjsStatus st = xjs_call(vm, fn, xjs_undefined(), 1, &arg, &out);
            uint64_t dt = bench_now_us() - t0;
            if (dt == 0) dt = 1;
            double result = 0.0;
            if (st != XJS_OK || !xjs_is_number(out) || !xjs_to_f64_fast(vm, out, &result) ||
                g_bind_calls != callbacks * BINDING_ITERATIONS) {
                bench_fail("bind14", name, "binding call check failed");
            }
            char check[128];
            int sz = snprintf(check, sizeof(check), "%.17g/%.17g/%u/%" PRIu32,
                              result, g_bind_position, g_bind_calls, g_bind_digest);
            if (i < 0) {
                memcpy(expected, check, (size_t)sz + 1);
                continue;
            }
            if (strcmp(expected, check) != 0) bench_fail("bind14", name, "checksum drift");
            int j = i;
            while (j && dt < sorted[j - 1]) {
                sorted[j] = sorted[j - 1];
                --j;
            }
            sorted[j] = dt;
        }
        XjsStats st_mem = {0};
        xjs_stats(vm, &st_mem);
        uint64_t med = sorted[BINDING_SAMPLES / 2];
        printf("  %-18s | %9.3f ms | %10.1f KiB | %s\n",
               name, (double)med / 1000.0, (double)st_mem.peak_bytes / 1024.0, expected);
        printf("RESULT|bind14|%s|%" PRIu64 "|%zu|%s\n", name, med, st_mem.peak_bytes, expected);
        fflush(stdout);
        xjs_unpin(vm, fn);
    }
    xjs_vm_destroy(vm);
}
#endif /* BENCH_HAS_XJS_STDLIB */

static uint64_t run_engine_hot_case(const HotCallCase *c, size_t *out_peak_bytes) {
    XjsConfig cfg = {.quiet_print = true, .memory_limit = g_sram_budget_bytes};
    XjsVm *vm = xjs_vm_create_with_frames(&cfg, XJS_BENCH_FRAMES);
    if (!vm) bench_fail("hot10", c->name, "xjs_vm_create_with_frames OOM");
    xjs_set_jit_enabled(vm, false);
    if (xjs_jit_enabled(vm)) bench_fail("hot10", c->name, "JIT unexpectedly active");

    XjsVal fn = xjs_undefined();
    if (xjs_eval(vm, c->source, strlen(c->source), &fn) != XJS_OK || !xjs_is_function(fn)) {
        bench_fail("hot10", c->name, xjs_last_error_msg(vm));
    }
    xjs_pin(vm, fn);
    XjsVal arg = xjs_i32(c->iterations);
    uint64_t samples[HOT_SAMPLES];
    for (int i = -HOT_WARMUPS; i < HOT_SAMPLES; i++) {
        XjsVal out = xjs_undefined();
        uint64_t t0 = bench_now_us();
        XjsStatus st = xjs_call(vm, fn, xjs_undefined(), 1, &arg, &out);
        uint64_t dt = bench_now_us() - t0;
        double val = xjs_is_i32(out) ? (double)xjs_as_i32(out) : xjs_as_f64(out);
        if (st != XJS_OK || !xjs_is_number(out) || val != (double)c->expected) {
            bench_fail("hot10", c->name, "unexpected return value");
        }
        if (i >= 0) samples[i] = dt ? dt : 1;
    }
    XjsStats stats = {0};
    xjs_stats(vm, &stats);
    if (out_peak_bytes) *out_peak_bytes = stats.peak_bytes;
    xjs_unpin(vm, fn);
    xjs_vm_destroy(vm);
    return median_u64(samples, HOT_SAMPLES);
}

static void verify_xjs_aot_roundtrip(void) {
    static const char k_aot_src[] =
        "function sq(x){return x*x;} let s=0; for(let i=1;i<=16;i++) s+=sq(i); s;";
    uint8_t *bc = NULL;
    size_t bc_len = 0;
    if (xjs_compile_bytecode(k_aot_src, sizeof(k_aot_src) - 1, &bc, &bc_len) != XJS_OK || !bc) {
        bench_fail("selftest", "xjb_aot", "xjs_compile_bytecode failed");
    }
    XjsConfig cfg = {.quiet_print = true};
    XjsVm *vm = xjs_vm_create_with_frames(&cfg, 32);
    XjsVal out = xjs_undefined();
    XjsStatus st = xjs_load_bytecode_ex(vm, bc, bc_len, XJS_BYTECODE_ROM_DATA, &out);
    if (st != XJS_OK || !xjs_is_number(out) ||
        (xjs_is_i32(out) ? xjs_as_i32(out) : (int)xjs_as_f64(out)) != 1496) {
        bench_fail("selftest", "xjb_aot", "xjs_load_bytecode_ex mismatch");
    }
    xjs_vm_destroy(vm);
    xjs_free_bytecode(bc);
}

#endif /* BENCH_ENGINE_XJS */

/* ═══════════════════════════════════════════════════════════════════════════
 * STANDALONE QUICKJS 2026-06-04 IMPLEMENTATION (quickjs.h ONLY)
 * ═══════════════════════════════════════════════════════════════════════════ */
#if BENCH_ENGINE_QJS

typedef struct {
    size_t peak_bytes;
} QjsPeakTracker;

static size_t qjs_usable_size(const void *ptr) {
    if (!ptr) return 0;
#if defined(ESP_PLATFORM)
    return heap_caps_get_allocated_size((void *)ptr);
#elif defined(__APPLE__)
    return malloc_size(ptr);
#else
    return malloc_usable_size((void *)ptr);
#endif
}

#if defined(__APPLE__) || defined(ESP_PLATFORM)
#define QJS_BENCH_OVERHEAD 0u
#else
#define QJS_BENCH_OVERHEAD 8u
#endif

static void *qjs_tracked_malloc(JSMallocState *s, size_t size) {
    if (size == 0 || s->malloc_size + size > s->malloc_limit) return NULL;
    void *ptr = malloc(size);
    if (!ptr) return NULL;
    s->malloc_count++;
    s->malloc_size += qjs_usable_size(ptr) + QJS_BENCH_OVERHEAD;
    QjsPeakTracker *tr = (QjsPeakTracker *)s->opaque;
    if (tr && s->malloc_size > tr->peak_bytes) tr->peak_bytes = s->malloc_size;
    return ptr;
}

static void qjs_tracked_free(JSMallocState *s, void *ptr) {
    if (!ptr) return;
    s->malloc_count--;
    size_t usz = qjs_usable_size(ptr) + QJS_BENCH_OVERHEAD;
    s->malloc_size = (s->malloc_size >= usz) ? (s->malloc_size - usz) : 0;
    free(ptr);
}

static void *qjs_tracked_realloc(JSMallocState *s, void *ptr, size_t size) {
    if (!ptr) return size ? qjs_tracked_malloc(s, size) : NULL;
    size_t old_usz = qjs_usable_size(ptr);
    if (size == 0) {
        s->malloc_count--;
        size_t tot = old_usz + QJS_BENCH_OVERHEAD;
        s->malloc_size = (s->malloc_size >= tot) ? (s->malloc_size - tot) : 0;
        free(ptr);
        return NULL;
    }
    if (size > old_usz && s->malloc_size + (size - old_usz) > s->malloc_limit) return NULL;
    void *nptr = realloc(ptr, size);
    if (!nptr) return NULL;
    size_t new_usz = qjs_usable_size(nptr);
    s->malloc_size = s->malloc_size + new_usz - old_usz;
    QjsPeakTracker *tr = (QjsPeakTracker *)s->opaque;
    if (tr && s->malloc_size > tr->peak_bytes) tr->peak_bytes = s->malloc_size;
    return nptr;
}

static const JSMallocFunctions k_qjs_tracked_mf = {
    qjs_tracked_malloc,
    qjs_tracked_free,
    qjs_tracked_realloc,
    qjs_usable_size,
};

static JSRuntime *create_qjs_bench_rt(QjsPeakTracker *tracker, JSContext **out_ctx) {
    tracker->peak_bytes = 0;
    JSRuntime *rt = JS_NewRuntime2(&k_qjs_tracked_mf, tracker);
    if (!rt) return NULL;
#if defined(ESP_PLATFORM)
    JS_SetMaxStackSize(rt, 48 * 1024);
    if (g_sram_budget_bytes > 0) {
        JS_SetMemoryLimit(rt, g_sram_budget_bytes);
        if (g_sram_budget_bytes < 1024u * 1024u) {
            JS_SetGCThreshold(rt, 32 * 1024);
        }
    }
#else
    JS_SetMaxStackSize(rt, 512 * 1024);
#endif
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return NULL;
    }
    *out_ctx = ctx;
    return rt;
}

static JSValue qjs_host_console_log(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    char line[256];
    size_t pos = 0;
    for (int i = 0; i < argc; i++) {
        if (i > 0 && pos + 1 < sizeof(line)) line[pos++] = ' ';
        size_t slen = 0;
        const char *sp = JS_ToCStringLen(ctx, &slen, argv[i]);
        if (sp && slen > 0) {
            size_t avail = sizeof(line) - 1 - pos;
            if (slen > avail) slen = avail;
            memcpy(line + pos, sp, slen);
            pos += slen;
        }
        if (sp) JS_FreeCString(ctx, sp);
    }
    line[pos] = '\0';
    append_log_slice(line, pos);
    return JS_UNDEFINED;
}

static uint64_t run_engine_script_once(const char *suite, const JsScriptCase *c,
                                       bool allow_oom, bool *out_oom,
                                       uint64_t *out_compile_us, size_t *out_peak_bytes) {
    if (out_oom) *out_oom = false;
    QjsPeakTracker tracker = {0};
    JSContext *ctx = NULL;
    JSRuntime *rt = create_qjs_bench_rt(&tracker, &ctx);
    if (!rt || !ctx) bench_fail(suite, c->name, "JS_NewRuntime2/JS_NewContext OOM");

    JSValue global = JS_GetGlobalObject(ctx);
    JSValue console_obj = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, console_obj, "log", JS_NewCFunction(ctx, qjs_host_console_log, "log", 1));
    JS_SetPropertyStr(ctx, global, "console", console_obj);
    JS_FreeValue(ctx, global);

    size_t wrapped_len = 0;
    char *wrapped = wrap_module_scope(c->source, &wrapped_len);
    if (!wrapped) bench_fail(suite, c->name, "wrap_module_scope OOM");

    reset_log_buf();
    uint64_t tc0 = bench_now_us();
    JSValue compiled = JS_Eval(ctx, wrapped, wrapped_len, c->name,
                               JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    uint64_t tc1 = bench_now_us();
    free(wrapped);
    if (JS_IsException(compiled)) {
        JSValue exc = JS_GetException(ctx);
        bench_fail(suite, c->name, JS_ToCString(ctx, exc));
    }

    uint64_t t0 = bench_now_us();
    JSValue res = JS_EvalFunction(ctx, compiled);
    bool ok = !JS_IsException(res);
    JS_FreeValue(ctx, res);
    while (ok && JS_IsJobPending(rt)) {
        JSContext *pctx = NULL;
        if (JS_ExecutePendingJob(rt, &pctx) < 0) ok = false;
    }
    uint64_t t1 = bench_now_us();

    if (out_compile_us) *out_compile_us = tc1 - tc0;
    if (out_peak_bytes) *out_peak_bytes = tracker.peak_bytes;

    if (!ok) {
        JSValue exc = JS_GetException(ctx);
        const char *emsg = JS_ToCString(ctx, exc);
        if (allow_oom && emsg && strstr(emsg, "out of memory") != NULL) {
            JS_FreeCString(ctx, emsg);
            JS_FreeValue(ctx, exc);
            if (out_oom) *out_oom = true;
            JS_FreeContext(ctx);
            JS_FreeRuntime(rt);
            return 0;
        }
        bench_fail(suite, c->name, emsg);
    }
    if (c->expected && c->expected[0] && strcmp(g_log_buf, c->expected) != 0) {
        char msg[320];
        snprintf(msg, sizeof(msg), "got '%s', expected '%s'", g_log_buf, c->expected);
        bench_fail(suite, c->name, msg);
    }

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return (t1 > t0) ? (t1 - t0) : 1;
}

static uint64_t run_engine_hot_case(const HotCallCase *c, size_t *out_peak_bytes) {
    QjsPeakTracker tracker = {0};
    JSContext *ctx = NULL;
    JSRuntime *rt = create_qjs_bench_rt(&tracker, &ctx);
    if (!rt || !ctx) bench_fail("hot10", c->name, "init OOM");

    JSValue fn = JS_Eval(ctx, c->source, strlen(c->source), "hot", JS_EVAL_TYPE_GLOBAL);
    if (!JS_IsFunction(ctx, fn)) bench_fail("hot10", c->name, "not a function");
    JSValue arg = JS_NewInt32(ctx, c->iterations);
    uint64_t samples[HOT_SAMPLES];
    for (int i = -HOT_WARMUPS; i < HOT_SAMPLES; i++) {
        double val = 0.0;
        uint64_t t0 = bench_now_us();
        JSValue out = JS_Call(ctx, fn, JS_UNDEFINED, 1, &arg);
        uint64_t dt = bench_now_us() - t0;
        if (!JS_IsNumber(out) || JS_ToFloat64(ctx, &val, out) != 0 || val != (double)c->expected) {
            bench_fail("hot10", c->name, "unexpected return value");
        }
        JS_FreeValue(ctx, out);
        if (i >= 0) samples[i] = dt ? dt : 1;
    }
    if (out_peak_bytes) *out_peak_bytes = tracker.peak_bytes;
    JS_FreeValue(ctx, arg);
    JS_FreeValue(ctx, fn);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return median_u64(samples, HOT_SAMPLES);
}

/* ── QuickJS Native Host Bindings Implementation ───────────────────────── */
static JSClassID g_qjs_panel_class;

static int qjs_interrupt_noop(JSRuntime *rt, void *opaque) {
    (void)rt; (void)opaque;
    return 0;
}

static JSValue qjs_bind_visit(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv) {
    (void)ctx; (void)self; (void)argc; (void)argv;
    ++g_bind_calls;
    return JS_UNDEFINED;
}

static JSValue qjs_bind_point(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv) {
    double *p = (double *)JS_GetOpaque2(ctx, self, g_qjs_panel_class);
    double x, y;
    if (!p || argc != 2 || JS_ToFloat64(ctx, &x, argv[0]) || JS_ToFloat64(ctx, &y, argv[1]))
        return JS_EXCEPTION;
    ++g_bind_calls;
    *p = x + y;
    return JS_UNDEFINED;
}

static JSValue qjs_bind_get_style(JSContext *ctx, JSValueConst self) {
    ++g_bind_calls;
    return JS_DupValue(ctx, self);
}

static JSValue qjs_bind_get_x(JSContext *ctx, JSValueConst self) {
    double *p = (double *)JS_GetOpaque2(ctx, self, g_qjs_panel_class);
    ++g_bind_calls;
    return p ? JS_NewFloat64(ctx, *p) : JS_EXCEPTION;
}

static JSValue qjs_bind_set_x(JSContext *ctx, JSValueConst self, JSValueConst value) {
    double *p = (double *)JS_GetOpaque2(ctx, self, g_qjs_panel_class);
    ++g_bind_calls;
    return p && !JS_ToFloat64(ctx, p, value) ? JS_UNDEFINED : JS_EXCEPTION;
}

static JSValue qjs_bind_set_label(JSContext *ctx, JSValueConst self, JSValueConst value) {
    (void)self;
    size_t len;
    const char *s = JS_ToCStringLen(ctx, &len, value);
    if (!s) return JS_EXCEPTION;
    ++g_bind_calls;
    for (size_t i = 0; i < len; ++i) g_bind_digest = g_bind_digest * 31u + (unsigned char)s[i];
    g_bind_digest = g_bind_digest * 31u + (uint32_t)len;
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry k_qjs_panel_members[] = {
    JS_CFUNC_DEF("visit", 0, qjs_bind_visit),
    JS_CFUNC_DEF("point", 2, qjs_bind_point),
    JS_CGETSET_DEF("style", qjs_bind_get_style, NULL),
    JS_CGETSET_DEF("x", qjs_bind_get_x, qjs_bind_set_x),
    JS_CGETSET_DEF("label", NULL, qjs_bind_set_label),
};

static void run_bindings_suite(void) {
    printf("\n========================================================================================================\n");
    printf(" [Suite 3] 14-Case Native Host Bindings (quickjs.h native, %d iterations x %d samples)\n",
           BINDING_ITERATIONS, BINDING_SAMPLES);
    printf("========================================================================================================\n");

    g_qjs_panel_class = 0;
    QjsPeakTracker tracker = {0};
    JSContext *ctx = NULL;
    JSRuntime *rt = create_qjs_bench_rt(&tracker, &ctx);
    if (!rt || !ctx) bench_fail("bind14", "init", "runtime OOM");
    JS_SetInterruptHandler(rt, qjs_interrupt_noop, NULL);
    JS_NewClassID(&g_qjs_panel_class);
    JSClassDef desc = {.class_name = "Panel"};
    if (JS_NewClass(rt, g_qjs_panel_class, &desc) != 0) bench_fail("bind14", "init", "JS_NewClass");
    JSValue proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, proto, k_qjs_panel_members,
                               sizeof(k_qjs_panel_members) / sizeof(k_qjs_panel_members[0]));
    JS_SetClassProto(ctx, g_qjs_panel_class, proto);
    JSValue receiver = JS_NewObjectClass(ctx, (int)g_qjs_panel_class);
    JS_SetOpaque(receiver, &g_bind_position);
    JSValue global = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, global, "c", receiver);
    JS_SetPropertyStr(ctx, global, "visit", JS_NewCFunction(ctx, qjs_bind_visit, "visit", 1));
    JS_FreeValue(ctx, global);

    for (size_t idx = 0; idx < sizeof(k_binding_cases) / sizeof(k_binding_cases[0]); ++idx) {
        const char *name = k_binding_cases[idx].name;
        unsigned callbacks = k_binding_cases[idx].callbacks;
        char source[512];
        int n = snprintf(source, sizeof(source),
                         "(function(n){function add(i){return i+1;}"
                         "let s=0;for(let i=0;i<n;i++){%s}return s+n;})",
                         k_binding_cases[idx].body);
        JSValue fn = JS_Eval(ctx, source, (size_t)n, "bindings.js", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(fn) || !JS_IsFunction(ctx, fn)) bench_fail("bind14", name, "eval failed");
        JSValue arg = JS_NewInt32(ctx, BINDING_ITERATIONS);
        uint64_t sorted[BINDING_SAMPLES];
        char expected[128];
        for (int i = -1; i < BINDING_SAMPLES; ++i) {
            JS_RunGC(rt);
            g_bind_position = 0.0;
            g_bind_calls = 0;
            g_bind_digest = 0;
            uint64_t t0 = bench_now_us();
            JSValue out = JS_Call(ctx, fn, JS_UNDEFINED, 1, &arg);
            uint64_t dt = bench_now_us() - t0;
            if (dt == 0) dt = 1;
            double result = 0.0;
            if (JS_IsException(out) || !JS_IsNumber(out) || JS_ToFloat64(ctx, &result, out) != 0 ||
                g_bind_calls != callbacks * BINDING_ITERATIONS) {
                bench_fail("bind14", name, "binding call check failed");
            }
            JS_FreeValue(ctx, out);
            char check[128];
            int sz = snprintf(check, sizeof(check), "%.17g/%.17g/%u/%" PRIu32,
                              result, g_bind_position, g_bind_calls, g_bind_digest);
            if (i < 0) {
                memcpy(expected, check, (size_t)sz + 1);
                continue;
            }
            if (strcmp(expected, check) != 0) bench_fail("bind14", name, "checksum drift");
            int j = i;
            while (j && dt < sorted[j - 1]) {
                sorted[j] = sorted[j - 1];
                --j;
            }
            sorted[j] = dt;
        }
        uint64_t med = sorted[BINDING_SAMPLES / 2];
        printf("  %-18s | %9.3f ms | %10.1f KiB | %s\n",
               name, (double)med / 1000.0, (double)tracker.peak_bytes / 1024.0, expected);
        printf("RESULT|bind14|%s|%" PRIu64 "|%zu|%s\n", name, med, tracker.peak_bytes, expected);
        fflush(stdout);
        JS_FreeValue(ctx, arg);
        JS_FreeValue(ctx, fn);
    }

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

#endif /* BENCH_ENGINE_QJS */

/* ═══════════════════════════════════════════════════════════════════════════
 * SUITE DRIVERS
 * ═══════════════════════════════════════════════════════════════════════════ */

#if BENCH_HAS_XJS_STDLIB || BENCH_ENGINE_QJS
static void run_script_suite(const char *suite_tag, const char *suite_title,
                             const JsScriptCase *cases, size_t count, int runs, bool allow_oom) {
    printf("\n========================================================================================================\n");
    printf(" %s (mode=%s, %d runs/case, median ms, compile excluded)\n",
           suite_title, BENCH_MODE_NAME, runs);
    printf("========================================================================================================\n");
    printf("  %-24s | %10s | %10s | %10s | %s\n",
           "Benchmark", "Exec ms", "Compile ms", "Peak KiB", "Check");
    printf("  -------------------------+------------+------------+------------+---------------\n");

    double total_ms = 0.0, compile_total_ms = 0.0;
    for (size_t idx = 0; idx < count; idx++) {
        const JsScriptCase *c = &cases[idx];
        uint64_t samples[16], comp_samples[16];
        size_t peak = 0;
        bool hit_oom = false;
        for (int r = 0; r < runs; r++) {
            size_t pk = 0;
            uint64_t comp_us = 0;
            bool oom = false;
            samples[r] = run_engine_script_once(suite_tag, c, allow_oom, &oom, &comp_us, &pk);
            comp_samples[r] = comp_us;
            if (pk > peak) peak = pk;
            if (oom) {
                hit_oom = true;
                break;
            }
        }
        if (hit_oom) {
            printf("  %-24s | %10s | %10.3f | %10.1f | OOM (8MB PSRAM)\n",
                   c->name, "OOM", (double)comp_samples[0] / 1000.0, (double)peak / 1024.0);
            printf("RESULT|%s|%s|0|%zu|OOM_8MB\n", suite_tag, c->name, peak);
            fflush(stdout);
            continue;
        }
        uint64_t med_us = median_u64(samples, (size_t)runs);
        uint64_t med_comp_us = median_u64(comp_samples, (size_t)runs);
        double ms = (double)med_us / 1000.0;
        double cms = (double)med_comp_us / 1000.0;
        total_ms += ms;
        compile_total_ms += cms;
        printf("  %-24s | %10.3f | %10.3f | %10.1f | OK (%s)\n",
               c->name, ms, cms, (double)peak / 1024.0, c->expected);
        printf("RESULT|%s|%s|%" PRIu64 "|%zu|%s\n",
               suite_tag, c->name, med_us, peak, c->expected);
        fflush(stdout);
    }
    printf("  -------------------------+------------+------------+------------+---------------\n");
    printf("  SUM (%2zu cases)           | %10.3f | %10.3f |\n", count, total_ms, compile_total_ms);
    fflush(stdout);
}
#endif

#if (BENCH_HAS_XJS_STDLIB || BENCH_ENGINE_QJS) && defined(XJS_WITH_EXT_APPS) && XJS_WITH_EXT_APPS
static uint64_t run_ext_app_case_once(const RaExtAppCase *c, uint64_t *out_boot_us,
                                      size_t *out_peak_bytes, uint32_t *out_nodes,
                                      uint64_t *out_hash) {
    RaHost h;
    memset(&h, 0, sizeof(h));
#if BENCH_ENGINE_XJS
    RaXjsPropTable pt;
    memset(&pt, 0, sizeof(pt));
    XjsConfig cfg = {0};
    cfg.quiet_print = true;
    cfg.memory_limit = g_sram_budget_bytes;
    h.vm = xjs_vm_create_with_frames(&cfg, XJS_BENCH_FRAMES);
    if (!h.vm) bench_fail("ext_apps", c->name, "xjs_vm_create_with_frames OOM");
    xjs_set_jit_enabled(h.vm, false);
    xjs_install_stdlib(h.vm);
    ra_host_init_dom(&h);
    ra_host_bind_engine(&h, &pt);
#else
    QjsPeakTracker tracker = {0};
    h.rt = create_qjs_bench_rt(&tracker, &h.ctx);
    if (!h.rt || !h.ctx) bench_fail("ext_apps", c->name, "create_qjs_bench_rt OOM");
    ra_host_init_dom(&h);
    ra_host_bind_engine(&h, NULL);
#endif

    if (!ra_host_eval(&h, k_ra_deterministic_rng_js, strlen(k_ra_deterministic_rng_js))) {
        bench_fail("ext_apps", c->name, "RNG setup failed");
    }
    if (c->init_js && !ra_host_eval(&h, c->init_js, strlen(c->init_js))) {
        bench_fail("ext_apps", c->name, "init_js failed");
    }

    uint64_t t0 = bench_now_us();
    bool ok = ra_host_eval(&h, (const char *)c->bundle, c->bundle_len);
    uint64_t t1 = bench_now_us();
    if (!ok) {
        bench_fail("ext_apps", c->name, "bundle evaluation failed");
    }

    for (int s = 0; s < 2; s++) {
        if (c->driver_js && !ra_host_eval(&h, c->driver_js, strlen(c->driver_js))) {
            bench_fail("ext_apps", c->name, "driver_js failed");
        }
        for (int f = 0; f < c->timer_steps; f++) {
            if (!ra_host_step_next_timer(&h)) break;
        }
    }
    ra_host_drain_microtasks(&h);
    uint64_t t2 = bench_now_us();

    uint32_t nodes = 0;
    uint64_t dom_h = UINT64_C(14695981039346656037);
    ra_count_and_hash_dom(h.app_root, &nodes, &dom_h);
    if (h.canvas_ops > 0) {
        dom_h ^= h.canvas_hash;
        dom_h = ra_fnv_i32(dom_h, (int32_t)h.canvas_ops);
    }

#if BENCH_ENGINE_XJS
    XjsStats stats = {0};
    xjs_stats(h.vm, &stats);
    if (out_peak_bytes) *out_peak_bytes = stats.peak_bytes;
    ra_host_release_js_refs(&h);
    xjs_vm_destroy(h.vm);
#else
    if (out_peak_bytes) *out_peak_bytes = tracker.peak_bytes;
    ra_host_release_js_refs(&h);
    JS_FreeContext(h.ctx);
    JS_FreeRuntime(h.rt);
#endif
    ra_host_destroy_c_memory(&h);

    if (out_boot_us) *out_boot_us = (t1 > t0) ? (t1 - t0) : 1;
    if (out_nodes) *out_nodes = nodes;
    if (out_hash) *out_hash = dom_h;
    return (t2 > t0) ? (t2 - t0) : 1;
}

static void run_ext_apps_suite(void) {
    printf("\n========================================================================================================\n");
    printf(" [Suite 5] Opt-in External Application Bundles (mode=%s, median of %d sessions)\n",
           BENCH_MODE_NAME, EXT_APP_RUNS);
    printf("========================================================================================================\n");
    printf("  %-24s | %10s | %10s | %10s | %s\n",
           "External Bundle", "Total ms", "Boot ms", "Peak KiB", "DOM Nodes & FNV64");
    printf("  -------------------------+------------+------------+------------+--------------------------\n");
    fflush(stdout);

    double total_ms = 0.0, boot_ms = 0.0;
    for (size_t i = 0; i < k_ext_app_case_count; i++) {
        const RaExtAppCase *c = &k_ext_app_cases[i];
        uint64_t tot_s[8], boot_s[8];
        size_t peak = 0;
        uint32_t nodes = 0;
        uint64_t hash = 0;
        for (int r = 0; r < EXT_APP_RUNS; r++) {
            size_t pk = 0;
            tot_s[r] = run_ext_app_case_once(c, &boot_s[r], &pk, &nodes, &hash);
            if (pk > peak) peak = pk;
        }
        uint64_t med_tot = median_u64(tot_s, EXT_APP_RUNS);
        uint64_t med_boot = median_u64(boot_s, EXT_APP_RUNS);
        total_ms += (double)med_tot / 1000.0;
        boot_ms += (double)med_boot / 1000.0;
        printf("  %-24s | %10.3f | %10.3f | %10.1f | nodes=%" PRIu32 " hash=%016" PRIx64 "\n",
               c->name, (double)med_tot / 1000.0, (double)med_boot / 1000.0,
               (double)peak / 1024.0, nodes, hash);
        printf("RESULT|ext_apps|%s|%" PRIu64 "|%zu|%" PRIu32 ":%016" PRIx64 "\n",
               c->name, med_tot, peak, nodes, hash);
        fflush(stdout);
    }
    printf("  -------------------------+------------+------------+------------+--------------------------\n");
    printf("  SUM (%2zu ext apps)        | %10.3f | %10.3f |\n", k_ext_app_case_count, total_ms, boot_ms);
    fflush(stdout);
}
#endif

static void run_hot_paths_suite(void) {
    const size_t count = sizeof(k_mcu_hot_paths) / sizeof(k_mcu_hot_paths[0]);
    printf("\n========================================================================================================\n");
    printf(" [Suite 2] 10-Case Warm Native Function Calls (mode=%s, %d warmups + median of %d calls)\n",
           BENCH_MODE_NAME, HOT_WARMUPS, HOT_SAMPLES);
    printf("========================================================================================================\n");
    printf("  %-20s | %10s | %10s | %s\n", "Warm call", "Call ms", "Peak KiB", "Expected");
    printf("  ---------------------+------------+------------+------------\n");

    for (size_t i = 0; i < count; i++) {
        const HotCallCase *c = &k_mcu_hot_paths[i];
        size_t peak = 0;
        uint64_t med_us = run_engine_hot_case(c, &peak);
        printf("  %-20s | %10.3f | %10.1f | %d\n",
               c->name, (double)med_us / 1000.0, (double)peak / 1024.0, c->expected);
        printf("RESULT|hot10|%s|%" PRIu64 "|%zu|%d\n",
               c->name, med_us, peak, c->expected);
        fflush(stdout);
    }
}

static size_t print_platform_banner_and_get_psram(void) {
    size_t psram_free = 0;
    printf("\n========================================================================================================\n");
    printf(" Standalone %s Benchmark Firmware (pointer_bits=%zu)\n",
           BENCH_MODE_NAME, sizeof(void *) * 8u);
#if defined(ESP_PLATFORM)
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    uint32_t flash_size = 0;
    esp_flash_get_size(NULL, &flash_size);
    size_t int_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    size_t int_largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    printf(" target=ESP32-S3 cores=%d rev=%u.%u cpu_mhz=%d flash=%u KiB\n",
           chip.cores, chip.revision / 100, chip.revision % 100,
           esp_clk_cpu_freq() / 1000000, (unsigned)(flash_size / 1024u));
    printf(" internal_dram_free=%zu B (%.1f KiB, largest_block=%.1f KiB) psram_free=%zu B (%.1f KiB)\n",
           int_free, (double)int_free / 1024.0, (double)int_largest / 1024.0,
           psram_free, (double)psram_free / 1024.0);
    if (psram_free >= 2u * 1024u * 1024u) {
        g_sram_budget_bytes = psram_free - 1024u * 1024u;
    } else if (psram_free == 0 && int_free > 48u * 1024u) {
        g_sram_budget_bytes = int_free - 24u * 1024u;
    }
#else
    psram_free = 8u * 1024u * 1024u;
    printf(" target=host-posix-preflight\n");
#endif
    printf("========================================================================================================\n");
    fflush(stdout);
    return psram_free;
}

static void run_all_benchmarks(void) {
    size_t psram_free = print_platform_banner_and_get_psram();
    (void)psram_free;

#if BENCH_ENGINE_XJS
    verify_xjs_aot_roundtrip();
#endif

#if BENCH_HAS_XJS_STDLIB || BENCH_ENGINE_QJS
    run_script_suite("mcu15", "[Suite 1] 15-Case MCU-Scaled Core & Aster Workloads",
                     k_mcu_cases, sizeof(k_mcu_cases) / sizeof(k_mcu_cases[0]), MCU_SCRIPT_RUNS, false);
#endif

    run_hot_paths_suite();

#if BENCH_HAS_XJS_STDLIB || BENCH_ENGINE_QJS
    run_bindings_suite();

    if (psram_free >= 6u * 1024u * 1024u) {
        run_script_suite("desk15", "[Suite 4] 15-Case Full Unscaled Desktop Workloads (8 MiB PSRAM)",
                         k_desktop_cases, sizeof(k_desktop_cases) / sizeof(k_desktop_cases[0]), DESKTOP_SCRIPT_RUNS, true);
#if defined(XJS_WITH_EXT_APPS) && XJS_WITH_EXT_APPS
        run_ext_apps_suite();
#endif
    } else {
        printf("\n[SKIP] Suite 4 requires >= 6 MiB free PSRAM (detected %.1f KiB).\n",
               (double)psram_free / 1024.0);
    }
#endif

    printf("\n[BENCH_DONE] mode=%s status=OK\n", BENCH_MODE_NAME);
    fflush(stdout);
}

#if defined(ESP_PLATFORM)
static void prewarm_newlib_locks(void) {
    /* Pre-initialize lazy Newlib / ESP-IDF static mutexes (s_time_lock, __tz_lock,
     * __env_lock, stdio locks) while internal DRAM is completely free, preventing
     * lazy xQueueCreateMutex() allocation during internal-DRAM-heavy JS workloads. */
    struct timeval tv;
    struct timespec ts;
    struct tm tm_buf;
    time_t now_s = 0;
    (void)gettimeofday(&tv, NULL);
    (void)clock_gettime(CLOCK_REALTIME, &ts);
    (void)getenv("TZ");
    tzset();
    (void)localtime_r(&now_s, &tm_buf);
    fflush(stdout);
    fflush(stderr);
}

void app_main(void) {
    prewarm_newlib_locks();
    start_dew_console_listener();
    run_all_benchmarks();
    /* Keep task idle while Core 1 dew_console_task stays ready for hands-free `download`/`status`. */
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
#else
int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    run_all_benchmarks();
    return 0;
}
#endif
