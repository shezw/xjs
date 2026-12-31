/*
 * XJS Engine
 * include/xjs_build.h    2026-12-28
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 *
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#ifndef XJS_BUILD_H
#define XJS_BUILD_H

#include <time.h>

/* Interpreter by default, including when compiling an entry directly. */
#if defined(XJS_ENABLE_JIT) && XJS_ENABLE_JIT && !defined(XJS_NO_JIT) && !defined(XJS_RUNTIME_ONLY)
#if defined(__aarch64__) || defined(_M_ARM64)
#define XJS_ARM64 1
#elif defined(__arm__) || defined(_M_ARM)
#define XJS_ARM32 1
#endif
#endif

#if !defined(XJS_ARM64) && !defined(XJS_ARM32) && !defined(XJS_NO_JIT)
#define XJS_NO_JIT 1
#endif

static inline const char *xjs_build_backend(void) {
#if defined(XJS_ARM64)
    return "arm64";
#elif defined(XJS_ARM32)
    return "arm32";
#else
    return "none";
#endif
}

/* Prefer monotonic time. Some C11 embedders build without POSIX features. */
#if defined(XJS_ASTER_EMBED)
double xjs_aster_monotonic_ms(void);
static inline double xjs_wait_clock_ms(void) {
    return xjs_aster_monotonic_ms();
}
#else
static inline double xjs_wait_clock_ms(void) {
#if defined(CLOCK_MONOTONIC) || defined(TIME_UTC)
    struct timespec ts;
#ifdef CLOCK_MONOTONIC
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0)
        return (double)ts.tv_sec * 1000 + (double)ts.tv_nsec / 1000000;
#endif
#ifdef TIME_UTC
    if (timespec_get(&ts, TIME_UTC) == TIME_UTC)
        return (double)ts.tv_sec * 1000 + (double)ts.tv_nsec / 1000000;
#endif
#endif
    return (double)clock() * 1000 / CLOCKS_PER_SEC;
}
#endif

/* An interpreter-only embedder still needs the parser, host functions,
 * dynamic module and GC roots. This switch only removes native dispatch. */
static inline int xjs_interpreter_only(void) {
#if defined(XJS_NO_JIT) || defined(XJS_RUNTIME_ONLY)
    return 1;
#else
    return 0;
#endif
}

/* Set only when compiling the standalone bytecode interpreter. */
static inline int xjs_runtime_only(void) {
#ifdef XJS_RUNTIME_ONLY
    return 1;
#else
    return 0;
#endif
}

#endif
