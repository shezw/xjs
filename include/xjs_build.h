// XJS Engine
// include/xjs_build.h    2026-12-28
//  ______     __  __     ______     ______     __     __
// /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
// \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
//  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
//   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
//
// @link    : https://github.com/shezw/xjs
// @author  : shezw
// @email   : hello@shezw.com

#ifndef XJS_BUILD_H
#define XJS_BUILD_H

#include <time.h>

/* Prefer monotonic time. Some C11 embedders build without POSIX features. */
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

/* Set only when compiling the standalone bytecode interpreter. All other
 * builds retain the per-isolate JIT, mutable module and embedding hooks. */
static inline int xjs_runtime_only(void) {
#ifdef XJS_RUNTIME_ONLY
    return 1;
#else
    return 0;
#endif
}

#endif
